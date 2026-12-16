// --- PLIK: src/usbdisk.c ---
// BUTELKA Z LISTEM (rozdział 13.2): pamięć USB jako dysk i dziennik jądra zapisywany na pamięć,
// z której wystartowaliśmy. Po próbie na prawdziwym komputerze wystarczy przełożyć pamięć do
// komputera roboczego i przeczytać dziennik - bez fotografowania ekranu.
//
// Trzy warstwy, od dołu:
//   1. PRZESYŁKI MASOWE - robi je sterownik kontrolera (xhci_bulk): porcja bajtów w jedną stronę.
//   2. PROTOKÓŁ "BULK-ONLY": każda rozmowa z pamięcią USB to trzy przesyłki:
//          koperta z rozkazem (CBW, 31 bajtów)  ->  dane (w jedną albo w drugą stronę)  ->  pokwitowanie (CSW, 13 bajtów)
//   3. ROZKAZY SCSI - w kopercie siedzi rozkaz z języka starych dysków SCSI: "przedstaw się",
//      "ile masz sektorów", "czytaj 8 sektorów od numeru N", "zapisz...".
//
// BEZPIECZEŃSTWO. Ten sterownik NIE udostępnia pamięci USB reszcie jądra jako dysku. Umie czytać
// dowolny sektor, ale pisze wyłącznie w obrębie JEDNEJ partycji: takiej, która ma w tablicy MBR
// rodzaj 0xDA i zaczyna się naszym nagłówkiem "ASCIIEMPIRE-LOG1". Pamięć bez takiej partycji
// zostaje nietknięta. Granice sprawdza jedna funkcja (log_write_sector) - nie ma innej drogi zapisu.

#include "usb.h"
#include "xhci.h"
#include "kprintf.h"
#include "console.h"
#include "task.h"
#include "timer.h"
#include "usbdisk.h"
#include "irqchip.h"
#include "smp.h"
#include "nvme.h"
#include "hda.h"
#include "net.h"
#include "screen.h"

#define SECTOR 512

// ---------------------------------------------------------------------
// Warstwa 2: koperta, dane, pokwitowanie
// ---------------------------------------------------------------------
typedef struct {
    unsigned int  signature;            // 0x43425355 = litery "USBC"
    unsigned int  tag;                  // Numer rozmowy: pokwitowanie musi go powtórzyć
    unsigned int  data_length;          // Ile bajtów danych spodziewamy się przesłać
    unsigned char flags;                // Bit 7: 1 = dane płyną do komputera
    unsigned char lun;                  // Numer "jednostki" w urządzeniu (czytnik kart ma ich kilka); u nas 0
    unsigned char command_length;       // Długość rozkazu SCSI (u nas 6 albo 10 bajtów; pole mieści do 16)
    unsigned char command[16];
} __attribute__((packed)) CommandWrapper;
_Static_assert(sizeof(CommandWrapper) == 31, "koperta CBW ma 31 bajtów");

typedef struct {
    unsigned int  signature;            // 0x53425355 = litery "USBS"
    unsigned int  tag;
    unsigned int  residue;              // Ilu bajtów danych NIE przesłano
    unsigned char status;               // 0 = dobrze, 1 = rozkaz się nie udał, 2 = błąd protokołu
} __attribute__((packed)) StatusWrapper;
_Static_assert(sizeof(StatusWrapper) == 13, "pokwitowanie CSW ma 13 bajtów");

typedef struct {
    int present;
    UsbDevice* device;
    unsigned int slot;
    unsigned int tag;
    unsigned int sectors;               // Pojemność w sektorach
    char vendor[9], product[17];
    unsigned int commands, failures;
    // Stan partycji dziennika
    int log_ready;
    unsigned int log_start, log_sectors;        // Położenie partycji na pamięci
    unsigned int slot_index, slot_sectors, slot_count, boot_number;
    unsigned int position;              // Dokąd doczytaliśmy dziennik jądra (bajty od startu)
    unsigned int stored;                // Ile bajtów tego startu leży już na pamięci
    unsigned int sectors_written;
    int full;
} UsbDisk;

static UsbDisk disk;                    // Obsługujemy jedną pamięć naraz - tę, z której wystartowaliśmy

// Jedna rozmowa. Kierunek danych: to_computer = 1 czytamy, 0 piszemy; length = 0 - rozkaz bez danych.
// Zwraca 0, gdy urządzenie pokwitowało rozkaz jako udany; -1 w każdym innym razie.
static int scsi(const unsigned char* command, unsigned char command_length, void* data, unsigned int length, int to_computer) {
    CommandWrapper cbw;
    for (unsigned int i = 0; i < sizeof(cbw); i++) ((unsigned char*)&cbw)[i] = 0;
    cbw.signature = 0x43425355;
    cbw.tag = ++disk.tag;
    cbw.data_length = length;
    cbw.flags = to_computer ? 0x80 : 0x00;
    cbw.command_length = command_length;
    for (int i = 0; i < command_length; i++) cbw.command[i] = command[i];
    disk.commands++;

    if (xhci_bulk(disk.slot, 0, &cbw, sizeof(cbw), 2000) != (int)sizeof(cbw)) { disk.failures++; return -1; }
    if (length > 0) {
        // Dane w porcjach po jednej stronie pamięci (4096 bajtów) - tyle mieści bufor sterownika kontrolera
        unsigned char* bytes = (unsigned char*)data;
        for (unsigned int done = 0; done < length; ) {
            unsigned int part = length - done > 4096 ? 4096 : length - done;
            int moved = xhci_bulk(disk.slot, to_computer, bytes + done, part, 5000);
            if (moved <= 0) { disk.failures++; return -1; }
            done += (unsigned int)moved;
            if ((unsigned int)moved < part) break;          // Urządzenie dało mniej, niż zamówiliśmy - resztę powie pokwitowanie
        }
    }
    StatusWrapper csw;
    if (xhci_bulk(disk.slot, 1, &csw, sizeof(csw), 5000) != (int)sizeof(csw)) { disk.failures++; return -1; }
    if (csw.signature != 0x53425355 || csw.tag != cbw.tag || csw.status != 0) { disk.failures++; return -1; }
    return 0;
}

// ---------------------------------------------------------------------
// Warstwa 3: rozkazy SCSI
// ---------------------------------------------------------------------
static int scsi_inquiry(unsigned char* reply36) {
    unsigned char c[6] = { 0x12, 0, 0, 0, 36, 0 };                  // INQUIRY: "przedstaw się", odpowiedź 36 bajtów
    return scsi(c, 6, reply36, 36, 1);
}

static int scsi_test_unit_ready() {
    unsigned char c[6] = { 0x00, 0, 0, 0, 0, 0 };                   // TEST UNIT READY: "gotowa?" - bez danych
    return scsi(c, 6, 0, 0, 1);
}

static int scsi_request_sense(unsigned char* reply18) {
    unsigned char c[6] = { 0x03, 0, 0, 0, 18, 0 };                  // REQUEST SENSE: "co poszło nie tak?"
    return scsi(c, 6, reply18, 18, 1);
}

static int scsi_read_capacity(unsigned int* last_sector, unsigned int* sector_size) {
    unsigned char c[10] = { 0x25, 0, 0, 0, 0, 0, 0, 0, 0, 0 };      // READ CAPACITY (10)
    unsigned char r[8];
    if (scsi(c, 10, r, 8, 1) < 0) return -1;
    // Liczby w SCSI zapisuje się od NAJSTARSZEGO bajtu - odwrotnie niż na procesorach x86
    *last_sector = ((unsigned int)r[0] << 24) | (r[1] << 16) | (r[2] << 8) | r[3];
    *sector_size = ((unsigned int)r[4] << 24) | (r[5] << 16) | (r[6] << 8) | r[7];
    return 0;
}

static void put_lba_and_count(unsigned char* c, unsigned int lba, unsigned int count) {
    c[2] = (unsigned char)(lba >> 24); c[3] = (unsigned char)(lba >> 16); c[4] = (unsigned char)(lba >> 8); c[5] = (unsigned char)lba;
    c[7] = (unsigned char)(count >> 8); c[8] = (unsigned char)count;
}

int usbdisk_read(unsigned int lba, unsigned int count, void* data) {
    if (!disk.present || count == 0 || count > 8 || lba >= disk.sectors || lba + count > disk.sectors) return -1;
    unsigned char c[10] = { 0x28, 0, 0, 0, 0, 0, 0, 0, 0, 0 };      // READ (10)
    put_lba_and_count(c, lba, count);
    return scsi(c, 10, data, count * SECTOR, 1);
}

// JEDYNA DROGA ZAPISU. Numer sektora liczony jest od początku partycji dziennika; cokolwiek
// wykracza poza nią, zostaje odrzucone, zanim powstanie rozkaz.
static int log_write_sector(unsigned int sector_in_partition, const void* data) {
    if (!disk.present || !disk.log_ready || sector_in_partition >= disk.log_sectors) return -1;
    unsigned int lba = disk.log_start + sector_in_partition;
    if (lba < disk.log_start || lba >= disk.sectors) return -1;
    unsigned char c[10] = { 0x2A, 0, 0, 0, 0, 0, 0, 0, 0, 0 };      // WRITE (10)
    put_lba_and_count(c, lba, 1);
    if (scsi(c, 10, (void*)data, SECTOR, 0) < 0) return -1;
    disk.sectors_written++;
    return 0;
}

// ---------------------------------------------------------------------
// Partycja dziennika
// ---------------------------------------------------------------------
// Sektor 0 partycji: nagłówek. Dalej "szuflady" - każdy start systemu dostaje następną,
// po ostatniej wracamy do pierwszej. Dzięki temu na pamięci zostaje kilka ostatnich startów
// (na przykład dwa uruchomienia do porównania w jednej wyprawie do drugiego komputera).
#define LOG_MAGIC "ASCIIEMPIRE-LOG1"
#define LOG_MAX_SLOTS 16
typedef struct {
    char magic[16];
    unsigned int slot_count;            // Ile jest szuflad
    unsigned int slot_sectors;          // Ile sektorów ma każda
    unsigned int next_slot;             // Którą szufladę weźmie następny start
    unsigned int boot_counter;          // Ile startów zapisano dotąd
    unsigned char reserved[32];
    struct { unsigned int boot_number; unsigned int bytes; } slots[LOG_MAX_SLOTS];
} __attribute__((packed)) LogHeader;

static unsigned char header_sector[SECTOR];
static unsigned char tail_sector[SECTOR];       // Ostatni, jeszcze niepełny sektor bieżącej szuflady

static int find_log_partition() {
    unsigned char mbr[SECTOR];
    if (usbdisk_read(0, 1, mbr) < 0) return 0;
    if (mbr[510] != 0x55 || mbr[511] != 0xAA) return 0;
    for (int i = 0; i < 4; i++) {
        const unsigned char* e = mbr + 446 + i * 16;
        if (e[4] != 0xDA) continue;                                 // Rodzaj 0xDA: "dane bez systemu plików"
        unsigned int start = e[8] | (e[9] << 8) | (e[10] << 16) | ((unsigned int)e[11] << 24);
        unsigned int count = e[12] | (e[13] << 8) | (e[14] << 16) | ((unsigned int)e[15] << 24);
        if (start == 0 || count < 2 || start >= disk.sectors || count > disk.sectors - start) continue;
        if (usbdisk_read(start, 1, header_sector) < 0) return 0;
        const LogHeader* h = (const LogHeader*)header_sector;
        for (int k = 0; k < 16; k++) if (h->magic[k] != LOG_MAGIC[k]) return 0;        // Partycja jest, pieczęci nie ma: nie nasza
        if (h->slot_count == 0 || h->slot_count > LOG_MAX_SLOTS || h->slot_sectors == 0) return 0;
        if (1 + (unsigned long long)h->slot_count * h->slot_sectors > count) return 0;  // Szuflady nie mieszczą się w partycji
        disk.log_start = start;
        disk.log_sectors = count;
        disk.slot_count = h->slot_count;
        disk.slot_sectors = h->slot_sectors;
        return 1;
    }
    return 0;
}

static int write_header() { return log_write_sector(0, header_sector); }

// Zajmujemy szufladę dla tego startu: numer z nagłówka, a nagłówek od razu wskazuje następną
static int open_slot() {
    LogHeader* h = (LogHeader*)header_sector;
    disk.slot_index = h->next_slot % disk.slot_count;
    disk.boot_number = h->boot_counter + 1;
    h->next_slot = (disk.slot_index + 1) % disk.slot_count;
    h->boot_counter = disk.boot_number;
    h->slots[disk.slot_index].boot_number = disk.boot_number;
    h->slots[disk.slot_index].bytes = 0;
    disk.stored = 0;
    disk.position = 0;
    disk.full = 0;
    return write_header();
}

// Dopisuje do szuflady wszystko, co przybyło w dzienniku jądra od poprzedniego razu.
// Pełne sektory zapisujemy raz; ostatni, niepełny - za każdym razem od nowa (dopełniony zerami).
static void flush_log() {
    if (!disk.log_ready || disk.full) return;
    unsigned int capacity = disk.slot_sectors * SECTOR;
    unsigned int first_sector = 1 + disk.slot_index * disk.slot_sectors;
    int changed = 0;
    while (disk.position != console_bytes_written() && disk.stored < capacity) {
        unsigned int in_sector = disk.stored % SECTOR;
        int n = console_copy(disk.position, (char*)tail_sector + in_sector, (int)(SECTOR - in_sector));
        if (n < 0) {
            // Koło dziennika zdążyło nadpisać to, czego nie zapisaliśmy: zaznaczamy dziurę i idziemy od końca koła
            static const char gap[] = "\n[... tu brakuje fragmentu dziennika: pamięć USB nie nadążyła ...]\n";
            unsigned int now = console_bytes_written();
            disk.position = now > 60000 ? now - 60000 : 0;
            for (unsigned int i = 0; gap[i] != 0 && in_sector + i < SECTOR; i++) { tail_sector[in_sector + i] = (unsigned char)gap[i]; n = (int)i + 1; }
        } else {
            if (n == 0) break;
            disk.position += (unsigned int)n;
        }
        disk.stored += (unsigned int)n;
        for (unsigned int i = disk.stored % SECTOR; i != 0 && i < SECTOR; i++) tail_sector[i] = 0;
        unsigned int sector = (disk.stored - 1) / SECTOR;
        if (log_write_sector(first_sector + sector, tail_sector) < 0) { disk.log_ready = 0; kprintf("[%u] Butelka: zapis na pamięć USB nie powiódł się - przestaję zapisywać dziennik\n", global_ticks); return; }
        changed = 1;
    }
    if (disk.stored >= capacity) disk.full = 1;
    if (changed) {
        ((LogHeader*)header_sector)->slots[disk.slot_index].bytes = disk.stored;
        if (write_header() < 0) disk.log_ready = 0;
    }
}

static volatile int flush_requested = 0;
void usbdisk_flush() { flush_requested = 1; }

// RAPORT SAMOCZYNNY. Na komputerze, na którym nie działa klawiatura, nie da się nacisnąć F9.
// Dlatego po dwudziestu sekundach od otwarcia szuflady pisarz sam wywołuje raporty, które
// zwykle zamawia się klawiszami - trafiają do dziennika, a z nim na pamięć.
static void automatic_report() {
    kprintf("[%u] Butelka: raport samoczynny (to samo co klawisze F9, F10, F12, / i W)\n", global_ticks);
    irqchip_report();
    clocks_report();
    smp_report();
    screen_stats_report();
    usb_report();
    nvme_report();
    hda_report();
    net_report();
}

// Wątek "pisarz pokładowy": co trzy sekundy (albo na życzenie) dopisuje dziennik na pamięć.
static void scribe_thread(void* arg) {
    (void)arg;
    unsigned int waited = 0, age = 0;
    int reported = 0;
    while (1) {
        task_sleep(10);
        waited += 10;
        age += 10;
        if (!reported && age >= 2000 && disk.log_ready) { reported = 1; automatic_report(); flush_log(); }
        if (!flush_requested && waited < 300) continue;
        waited = 0;
        if (flush_requested) { flush_requested = 0; flush_log(); kprintf("[%u] Butelka: dziennik zapisany na życzenie (%u bajtów w szufladzie %u)\n", global_ticks, disk.stored, disk.slot_index); }
        flush_log();
    }
}

// ---------------------------------------------------------------------
// Podłączanie i odłączanie
// ---------------------------------------------------------------------
static void trim_copy(char* out, const unsigned char* in, int length) {
    while (length > 0 && (in[length - 1] == ' ' || in[length - 1] == 0)) length--;
    for (int i = 0; i < length; i++) out[i] = (in[i] >= 32 && in[i] < 127) ? (char)in[i] : '?';
    out[length] = 0;
}

int usbdisk_attach(UsbDevice* device) {
    if (disk.present) return 0;
    // Szukamy interfejsu klasy 8 (pamięć masowa), podklasy 6 (rozkazy SCSI), protokołu 0x50 ("Bulk-Only")
    const UsbInterface* interface = 0;
    for (int i = 0; i < device->interface_count; i++) {
        const UsbInterface* f = &device->interfaces[i];
        if (f->interface_class == 8 && f->subclass == 6 && f->protocol == 0x50) { interface = f; break; }
    }
    if (interface == 0) return 0;
    const UsbEndpoint* out = 0; const UsbEndpoint* in = 0;
    for (int e = 0; e < interface->endpoint_count; e++) {
        const UsbEndpoint* p = &interface->endpoints[e];
        if ((p->attributes & 3) != 2) continue;                     // 2 = punkt masowy
        if (p->address & 0x80) { if (in == 0) in = p; } else { if (out == 0) out = p; }
    }
    if (out == 0 || in == 0) { kprintf("[%u] Butelka: pamięć w porcie %u nie ma pary punktów masowych\n", global_ticks, device->port); return 0; }

    if (xhci_control(device->slot, 0x00, 9, device->configuration_value, 0, 0, 0) < 0) return 0;       // SET_CONFIGURATION
    if (!xhci_open_bulk(device->slot, out->address, out->max_packet_size & 0x7FF, in->address, in->max_packet_size & 0x7FF)) return 0;

    disk.device = device;
    disk.slot = device->slot;
    disk.tag = 0;
    disk.commands = disk.failures = 0;
    disk.log_ready = 0;
    disk.present = 1;

    unsigned char inquiry[36];
    if (scsi_inquiry(inquiry) < 0) { kprintf("[%u] Butelka: pamięć w porcie %u nie odpowiada na rozkaz INQUIRY\n", global_ticks, device->port); disk.present = 0; return 0; }
    trim_copy(disk.vendor, inquiry + 8, 8);
    trim_copy(disk.product, inquiry + 16, 16);

    // Świeżo podłączona pamięć często odpowiada kilka razy "jeszcze nie": pytamy do skutku, z umiarem
    int ready = 0;
    for (int attempt = 0; attempt < 20 && !ready; attempt++) {
        if (scsi_test_unit_ready() == 0) { ready = 1; break; }
        unsigned char sense[18];
        scsi_request_sense(sense);                                  // Odebranie opisu błędu "odblokowuje" urządzenie
        task_sleep(10);
    }
    unsigned int last = 0, size = 0;
    if (!ready || scsi_read_capacity(&last, &size) < 0 || size != SECTOR || last == 0xFFFFFFFF) {
        kprintf("[%u] Butelka: pamięć \"%s %s\" w porcie %u nie podała pojemności w sektorach po 512 bajtów - pomijam\n",
                global_ticks, disk.vendor, disk.product, device->port);
        disk.present = 0;
        return 0;
    }
    disk.sectors = last + 1;
    kprintf("[%u] Butelka: pamięć USB \"%s %s\" w porcie %u: %u sektorów po 512 bajtów (%u MB), protokół Bulk-Only, rozkazy SCSI\n",
            global_ticks, disk.vendor, disk.product, device->port, disk.sectors, disk.sectors / 2048);

    if (!find_log_partition()) {
        kprintf("[%u] Butelka: na tej pamięci nie ma partycji dziennika z pieczęcią \"%s\" - niczego na niej nie zapisuję\n", global_ticks, LOG_MAGIC);
        return 1;
    }
    disk.log_ready = 1;
    if (open_slot() < 0) { disk.log_ready = 0; kprintf("[%u] Butelka: nie udało się zapisać nagłówka dziennika\n", global_ticks); return 1; }
    kprintf("[%u] Butelka: partycja dziennika od sektora %u (%u sektorów); ten start ma numer %u i pisze do szuflady %u z %u (po %u KB)\n",
            global_ticks, disk.log_start, disk.log_sectors, disk.boot_number, disk.slot_index, disk.slot_count, disk.slot_sectors / 2);
    flush_log();
    static int scribe_started = 0;
    if (!scribe_started) { scribe_started = 1; task_create("pisarz pokładowy", scribe_thread, 0); }
    return 1;
}

void usbdisk_detach(UsbDevice* device) {
    if (!disk.present || disk.device != device) return;
    disk.present = 0;
    disk.log_ready = 0;
    kprintf("[%u] Butelka: pamięć USB wyjęta\n", global_ticks);
}

void usbdisk_report() {
    if (!disk.present) { kprintf("      Butelka: brak pamięci USB obsługiwanej przez sterownik pamięci masowej\n"); return; }
    kprintf("      Butelka: \"%s %s\", %u MB; rozmów %u, nieudanych %u\n", disk.vendor, disk.product, disk.sectors / 2048, disk.commands, disk.failures);
    if (disk.log_ready) kprintf("               dziennik: start nr %u, szuflada %u, zapisano %u bajtów (%u zapisów sektorów)%s\n",
                                disk.boot_number, disk.slot_index, disk.stored, disk.sectors_written, disk.full ? ", SZUFLADA PEŁNA" : "");
    else kprintf("               dziennik: nie zapisuję (brak partycji z pieczęcią albo błąd zapisu)\n");
}
