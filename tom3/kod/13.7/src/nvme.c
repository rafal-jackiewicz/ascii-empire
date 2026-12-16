// --- PLIK: src/nvme.c ---
// DYSK NVMe. Część pierwsza (rozdział 13.3): znaleźć kontroler, uruchomić go i poprosić, żeby się
// przedstawił. Część druga (rozdział 13.4, niżej): kolejki danych, odczyt sektorów, tablica partycji.
// Zapisu ten sterownik nie umie i nie ma umieć.
//
// NVMe to pierwszy w tej książce sterownik urządzenia, które zaprojektowano OD POCZĄTKU dla
// szybkiej pamięci, bez dziedzictwa po dyskach talerzowych. Cała rozmowa to dwie kolejki w pamięci:
//   KOLEJKA ZGŁOSZEŃ   - my wpisujemy rozkazy (po 64 bajty każdy),
//   KOLEJKA UKOŃCZEŃ   - kontroler wpisuje pokwitowania (po 16 bajtów).
// Do tego dwa "dzwonki": rejestry, którymi mówimy "dopisałem rozkazy do numeru N" oraz
// "przeczytałem pokwitowania do numeru M". Kontroler xHCI z rozdziału 3 działa bardzo podobnie -
// tyle że tam pierścień zamykała specjalna kartka, a tu kolejka po prostu zawija się po ostatnim miejscu.
//
// Pierwsza para kolejek ma numer 0 i służy do zarządzania ("admin"): pytań o budowę dysku
// i zakładania następnych kolejek. Na ten etap wystarcza.

#include "io.h"
#include "kprintf.h"
#include "pci.h"
#include "pmm.h"
#include "vmm.h"
#include "hpet.h"
#include "timer.h"
#include "nvme.h"

// REJESTRY KONTROLERA (leżą w pamięci wskazanej przez BAR0)
#define REG_CAP     0x00        // Możliwości (64 bity): rozmiar kolejek, czas oczekiwania, odstęp dzwonków
#define REG_VS      0x08        // Wersja specyfikacji, której trzyma się kontroler
#define REG_INTMS   0x0C        // Wpisanie jedynek MASKUJE przerwania (na tym etapie nie chcemy żadnych)
#define REG_CC      0x14        // Ustawienia: bit 0 = włącz, rozmiary wpisów kolejek, rozmiar strony
#define REG_CSTS    0x1C        // Stan: bit 0 = gotowy, bit 1 = błąd krytyczny
#define REG_AQA     0x24        // Rozmiary kolejek zarządzania (liczba miejsc minus 1)
#define REG_ASQ     0x28        // Adres fizyczny kolejki zgłoszeń nr 0 (64 bity)
#define REG_ACQ     0x30        // Adres fizyczny kolejki ukończeń nr 0 (64 bity)
#define REG_DOORBELLS 0x1000    // Dzwonki: dla kolejki nr y zgłoszenia pod 2y, ukończenia pod 2y+1 (razy odstęp)

#define QUEUE_SLOTS 64          // Tyle miejsc dajemy obu kolejkom zarządzania (strona 4 KB mieści 64 rozkazy)

// ROZKAZ: 64 bajty. Znaczenie pól cdw10-cdw15 zależy od rozkazu.
typedef struct {
    unsigned int cdw0;                  // Bity 0-7: kod rozkazu; bity 16-31: nasz numer rozkazu (wróci w pokwitowaniu)
    unsigned int nsid;                  // Numer "przestrzeni nazw", czyli dysku logicznego wewnątrz urządzenia (od 1)
    unsigned int cdw2, cdw3;
    u64 metadata;
    u64 prp1, prp2;                     // Adresy fizyczne stron z danymi
    unsigned int cdw10, cdw11, cdw12, cdw13, cdw14, cdw15;
} __attribute__((packed)) NvmeCommand;
_Static_assert(sizeof(NvmeCommand) == 64, "rozkaz NVMe ma 64 bajty");

// POKWITOWANIE: 16 bajtów.
typedef struct {
    unsigned int result;                // Wynik zależny od rozkazu
    unsigned int reserved;
    unsigned short sq_head;             // Dokąd kontroler doczytał kolejkę zgłoszeń
    unsigned short sq_id;
    unsigned short command_id;          // Numer rozkazu, którego dotyczy
    unsigned short status;              // Bit 0: "faza" (patrz niżej); bity 1-15: kod wyniku, 0 = dobrze
} __attribute__((packed)) NvmeCompletion;
_Static_assert(sizeof(NvmeCompletion) == 16, "pokwitowanie NVMe ma 16 bajtów");

#define ADMIN_IDENTIFY 0x06     // Rozkaz zarządzania "przedstaw się"

static PciDevice* nvme_pci = 0;
static volatile unsigned char* regs = 0;
static unsigned int doorbell_stride = 4;        // Odstęp między dzwonkami w bajtach: 4 << CAP.DSTRD
static NvmeCommand* admin_sq = 0;
static volatile NvmeCompletion* admin_cq = 0;
static unsigned int sq_tail = 0, cq_head = 0, cq_phase = 1;
static unsigned short next_command_id = 1;
static unsigned char* identify_page = 0;
static uptr identify_physical = 0;

NvmeInfo nvme_info;             // Co kontroler o sobie powiedział (dla raportu i dla następnego etapu)

static unsigned int reg32(unsigned int offset) { return *(volatile unsigned int*)(regs + offset); }
static void reg32_write(unsigned int offset, unsigned int value) { *(volatile unsigned int*)(regs + offset) = value; }
static u64 reg64(unsigned int offset) { return (u64)reg32(offset) | ((u64)reg32(offset + 4) << 32); }
static void reg64_write(unsigned int offset, u64 value) { reg32_write(offset, (unsigned int)value); reg32_write(offset + 4, (unsigned int)(value >> 32)); }

// Milisekundy do odmierzania czasu oczekiwania: z zegara HPET, a gdy go nie ma - z tyknięć
static unsigned long long now_ms() {
    return hpet_present ? hpet_now_ns() / 1000000 : (unsigned long long)global_ticks * 10;
}

// Czeka, aż bit "gotowy" rejestru stanu przyjmie podaną wartość. Kontroler sam mówi w rejestrze CAP,
// ile najdłużej może to potrwać (pole TO, w jednostkach po pół sekundy) - nie zgadujemy.
static int wait_ready(unsigned int wanted, unsigned int timeout_ms) {
    unsigned long long deadline = now_ms() + timeout_ms;
    while (now_ms() < deadline) {
        unsigned int status = reg32(REG_CSTS);
        if (status & 2) return 0;                       // Bit 1: kontroler zgłasza błąd krytyczny
        if ((status & 1) == wanted) return 1;
        __asm__ volatile("pause");
    }
    return 0;
}

// JEDEN ROZKAZ ZARZĄDZANIA, bez przerwań: wpisujemy rozkaz, dzwonimy, patrzymy w kolejkę ukończeń.
// Skąd wiadomo, że pod cq_head leży NOWE pokwitowanie, a nie stare z poprzedniego okrążenia?
// Z bitu "fazy": kontroler odwraca go przy każdym okrążeniu kolejki. Czekamy na wpis z fazą,
// której się spodziewamy - dokładnie jak z bitem cyklu w kontrolerze xHCI.
// Zwraca kod wyniku (0 = dobrze) albo -1, gdy kontroler nie odpowiedział.
static int admin_command(NvmeCommand* command, unsigned int* result) {
    unsigned short id = next_command_id++;
    command->cdw0 = (command->cdw0 & 0xFF) | ((unsigned int)id << 16);
    admin_sq[sq_tail] = *command;
    sq_tail = (sq_tail + 1) % QUEUE_SLOTS;
    reg32_write(REG_DOORBELLS + 0 * doorbell_stride, sq_tail);          // Dzwonek zgłoszeń kolejki 0

    unsigned long long deadline = now_ms() + 2000;
    while ((admin_cq[cq_head].status & 1) != cq_phase) {
        if (now_ms() >= deadline) return -1;
        __asm__ volatile("pause");
    }
    NvmeCompletion done = admin_cq[cq_head];
    if (++cq_head == QUEUE_SLOTS) { cq_head = 0; cq_phase ^= 1; }
    reg32_write(REG_DOORBELLS + 1 * doorbell_stride, cq_head);          // Dzwonek ukończeń kolejki 0: "przeczytałem"
    if (done.command_id != id) return -1;
    if (result) *result = done.result;
    return done.status >> 1;
}

// Napisy w odpowiedzi "przedstaw się" są dopełnione spacjami i nie kończą się zerem
static void copy_text(char* out, const unsigned char* in, int length) {
    while (length > 0 && (in[length - 1] == ' ' || in[length - 1] == 0)) length--;
    for (int i = 0; i < length; i++) out[i] = (in[i] >= 32 && in[i] < 127) ? (char)in[i] : '?';
    out[length] = 0;
}

static int identify(unsigned int cns, unsigned int nsid) {
    NvmeCommand c;
    for (unsigned int i = 0; i < sizeof(c); i++) ((unsigned char*)&c)[i] = 0;
    for (int i = 0; i < 4096; i++) identify_page[i] = 0;
    c.cdw0 = ADMIN_IDENTIFY;
    c.nsid = nsid;
    c.prp1 = identify_physical;         // Odpowiedź ma zawsze 4096 bajtów: jedna strona
    c.cdw10 = cns;                      // 1 = opis kontrolera, 0 = opis przestrzeni nazw o numerze nsid
    return admin_command(&c, 0);
}

// =====================================================================
// CZĘŚĆ DRUGA (rozdział 13.4): kolejki danych i odczyt sektorów
// =====================================================================
// Kolejki nr 0 służą wyłącznie do zarządzania. Dane płyną osobną parą kolejek - zakładamy jedną,
// o numerze 1, dwoma rozkazami zarządzania: najpierw kolejka UKOŃCZEŃ (bo kolejka zgłoszeń musi
// przy założeniu wskazać, gdzie mają trafiać jej pokwitowania), potem kolejka ZGŁOSZEŃ.
//
// W TYM PLIKU NIE MA ROZKAZU ZAPISU. Nie "jest wyłączony" ani "jest zablokowany" - nie istnieje.
// Na cudzym komputerze dysk NVMe to dysk z systemem właściciela; najpewniejszą blokadą zapisu
// jest brak kodu, który umiałby zapisać.
#define ADMIN_CREATE_SQ 0x01
#define ADMIN_CREATE_CQ 0x05
#define NVM_READ        0x02    // Jedyny rozkaz z zestawu "NVM", jakiego używamy

static NvmeCommand* io_sq = 0;
static volatile NvmeCompletion* io_cq = 0;
static unsigned int io_tail = 0, io_head = 0, io_phase = 1;
static unsigned char* io_page = 0;              // Strona na dane jednego odczytu
static uptr io_page_physical = 0;
static unsigned int reads_done = 0, reads_failed = 0;
static int io_ready = 0;

static int nvme_io_start() {
    uptr sq_physical = pmm_alloc_frame_low(), cq_physical = pmm_alloc_frame_low();
    io_page_physical = pmm_alloc_frame_low();
    if (!sq_physical || !cq_physical || !io_page_physical) return 0;
    io_sq = (NvmeCommand*)P2V(sq_physical);
    io_cq = (volatile NvmeCompletion*)P2V(cq_physical);
    io_page = (unsigned char*)P2V(io_page_physical);
    for (int i = 0; i < 4096; i++) { ((unsigned char*)io_sq)[i] = 0; ((volatile unsigned char*)io_cq)[i] = 0; }
    io_tail = io_head = 0;
    io_phase = 1;

    NvmeCommand c;
    for (unsigned int i = 0; i < sizeof(c); i++) ((unsigned char*)&c)[i] = 0;
    c.cdw0 = ADMIN_CREATE_CQ;
    c.prp1 = cq_physical;
    c.cdw10 = ((QUEUE_SLOTS - 1) << 16) | 1;    // Rozmiar (minus 1) i numer kolejki: 1
    c.cdw11 = 1;                                // Bit 0: kolejka leży w jednym kawałku pamięci; bit 1 (przerwania) zgaszony
    int code = admin_command(&c, 0);
    if (code != 0) { kprintf("NVMe: nie udało się założyć kolejki ukończeń nr 1 (wynik %d)\n", code); return 0; }

    for (unsigned int i = 0; i < sizeof(c); i++) ((unsigned char*)&c)[i] = 0;
    c.cdw0 = ADMIN_CREATE_SQ;
    c.prp1 = sq_physical;
    c.cdw10 = ((QUEUE_SLOTS - 1) << 16) | 1;
    c.cdw11 = (1u << 16) | 1;                   // Pokwitowania do kolejki ukończeń nr 1; jeden kawałek pamięci
    code = admin_command(&c, 0);
    if (code != 0) { kprintf("NVMe: nie udało się założyć kolejki zgłoszeń nr 1 (wynik %d)\n", code); return 0; }
    io_ready = 1;
    return 1;
}

// ODCZYT: najwyżej tyle sektorów, ile mieści jedna strona pamięci (8 sektorów po 512 bajtów).
// Zwraca 0, gdy się udało. Wolno wołać z jednego wątku naraz.
int nvme_read(u64 lba, unsigned int count, void* out) {
    if (!io_ready || nvme_info.sector_size == 0 || count == 0 || count * nvme_info.sector_size > 4096) return -1;
    if (lba >= nvme_info.sectors || count > nvme_info.sectors - lba) return -1;

    NvmeCommand c;
    for (unsigned int i = 0; i < sizeof(c); i++) ((unsigned char*)&c)[i] = 0;
    unsigned short id = next_command_id++;
    c.cdw0 = NVM_READ | ((unsigned int)id << 16);
    c.nsid = 1;
    c.prp1 = io_page_physical;
    c.cdw10 = (unsigned int)lba;                // Numer pierwszego sektora: dolna połowa...
    c.cdw11 = (unsigned int)(lba >> 32);        // ...i górna
    c.cdw12 = count - 1;                        // Liczba sektorów MINUS JEDEN (zero znaczy "jeden")
    io_sq[io_tail] = c;
    io_tail = (io_tail + 1) % QUEUE_SLOTS;
    reg32_write(REG_DOORBELLS + 2 * doorbell_stride, io_tail);          // Dzwonek zgłoszeń kolejki 1

    unsigned long long deadline = now_ms() + 5000;
    while ((io_cq[io_head].status & 1) != io_phase) {
        if (now_ms() >= deadline) { reads_failed++; return -1; }
        __asm__ volatile("pause");
    }
    NvmeCompletion done = io_cq[io_head];
    if (++io_head == QUEUE_SLOTS) { io_head = 0; io_phase ^= 1; }
    reg32_write(REG_DOORBELLS + 3 * doorbell_stride, io_head);          // Dzwonek ukończeń kolejki 1
    if (done.command_id != id || (done.status >> 1) != 0) { reads_failed++; return -1; }
    unsigned char* bytes = (unsigned char*)out;
    for (unsigned int i = 0; i < count * nvme_info.sector_size; i++) bytes[i] = io_page[i];
    reads_done++;
    return 0;
}

// =====================================================================
// TABLICA PARTYCJI: co leży na tym dysku?
// =====================================================================
// Suma kontrolna CRC-32 - ta sama, którą program mkgpt z rozdziału 12.1 liczył przy ZAPISIE tablicy GPT.
// Tu służy do sprawdzenia cudzej tablicy przy odczycie.
static unsigned int crc32(const unsigned char* data, unsigned int length) {
    unsigned int crc = 0xFFFFFFFF;
    for (unsigned int i = 0; i < length; i++) {
        crc ^= data[i];
        for (int bit = 0; bit < 8; bit++) crc = (crc >> 1) ^ (0xEDB88320 & (0u - (crc & 1)));
    }
    return ~crc;
}

static unsigned int le32(const unsigned char* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((unsigned int)p[3] << 24); }
static u64 le64(const unsigned char* p) { return (u64)le32(p) | ((u64)le32(p + 4) << 32); }

// Kilka rodzajów partycji GPT, które warto umieć nazwać. Identyfikator leży na dysku w kolejności
// opisanej w rozdziale 12.1 (pierwsze trzy pola "od końca"); tu wpisane są gotowe bajty z dysku.
static const struct { unsigned char id[16]; const char* name; } gpt_kinds[] = {
    { { 0x28, 0x73, 0x2A, 0xC1, 0x1F, 0xF8, 0xD2, 0x11, 0xBA, 0x4B, 0x00, 0xA0, 0xC9, 0x3E, 0xC9, 0x3B }, "systemowa EFI" },
    { { 0xAF, 0x3D, 0xC6, 0x0F, 0x83, 0x84, 0x72, 0x47, 0x8E, 0x79, 0x3D, 0x69, 0xD8, 0x47, 0x7D, 0xE4 }, "system plików Linuksa" },
    { { 0x6D, 0xFD, 0x57, 0x06, 0xAB, 0xA4, 0xC4, 0x43, 0x84, 0xE5, 0x09, 0x33, 0xC8, 0x4B, 0x4F, 0x4F }, "pamięć wymiany Linuksa" },
    { { 0xA2, 0xA0, 0xD0, 0xEB, 0xE5, 0xB9, 0x33, 0x44, 0x87, 0xC0, 0x68, 0xB6, 0xB7, 0x26, 0x99, 0xC7 }, "dane (Windows)" },
    { { 0x16, 0xE3, 0xC9, 0xE3, 0x5C, 0x0B, 0xB8, 0x4D, 0x81, 0x7D, 0xF9, 0x2D, 0xF0, 0x02, 0x15, 0xAE }, "zarezerwowana (Windows)" },
};

static const char* gpt_kind_name(const unsigned char* id) {
    for (unsigned int k = 0; k < sizeof(gpt_kinds) / sizeof(gpt_kinds[0]); k++) {
        int same = 1;
        for (int i = 0; i < 16; i++) if (gpt_kinds[k].id[i] != id[i]) { same = 0; break; }
        if (same) return gpt_kinds[k].name;
    }
    return "inna";
}

// Raport o partycjach może zamówić gra (rozkaz "nvme") i pisarz pokładowy (raport samoczynny) -
// dwa różne wątki. Odczyt korzysta z jednej strony pamięci i jednej kolejki, więc drugi chętny
// nie czeka, tylko rezygnuje: flaga ustawiana rozkazem, który sprawdza i zajmuje w jednym kroku.
static volatile int report_busy = 0;
static void report_partitions_locked();

static void report_partitions() {
    if (__sync_lock_test_and_set(&report_busy, 1)) { kprintf("NVMe: dysk czyta właśnie ktoś inny - spróbuj za chwilę\n"); return; }
    report_partitions_locked();
    __sync_lock_release(&report_busy);
}

static void report_partitions_locked() {
    static unsigned char sector[4096];
    if (nvme_info.sector_size != 512) { kprintf("NVMe: tablicę partycji umiemy czytać tylko z sektorów po 512 bajtów\n"); return; }
    if (nvme_read(0, 1, sector) < 0) { kprintf("NVMe: odczyt sektora 0 nie powiódł się\n"); return; }
    if (sector[510] != 0x55 || sector[511] != 0xAA) { kprintf("NVMe: sektor 0 nie ma znacznika 55 AA - dysk bez tablicy partycji\n"); return; }

    int protective = 0;
    for (int i = 0; i < 4; i++) if (sector[446 + i * 16 + 4] == 0xEE) protective = 1;
    if (!protective) {
        kprintf("NVMe: tablica partycji MBR:\n");
        for (int i = 0; i < 4; i++) {
            const unsigned char* e = sector + 446 + i * 16;
            if (e[4] == 0) continue;
            kprintf("      partycja %d: rodzaj 0x%02x, od sektora %u, %u MB\n", i + 1, e[4], le32(e + 8), le32(e + 12) / 2048);
        }
        return;
    }

    // Wpis ochronny (rodzaj 0xEE): prawdziwa tablica to GPT, jej nagłówek leży w sektorze 1
    if (nvme_read(1, 1, sector) < 0) { kprintf("NVMe: odczyt nagłówka GPT nie powiódł się\n"); return; }
    static const char signature[8] = { 'E', 'F', 'I', ' ', 'P', 'A', 'R', 'T' };
    for (int i = 0; i < 8; i++) if (sector[i] != (unsigned char)signature[i]) { kprintf("NVMe: w sektorze 1 nie ma nagłówka GPT\n"); return; }
    unsigned int header_size = le32(sector + 12), stored_crc = le32(sector + 16);
    u64 entries_lba = le64(sector + 72);
    unsigned int entry_count = le32(sector + 80), entry_size = le32(sector + 84);
    int header_ok = 0;
    if (header_size >= 92 && header_size <= 512) {
        sector[16] = sector[17] = sector[18] = sector[19] = 0;         // Sumę liczy się z polem sumy wyzerowanym
        header_ok = crc32(sector, header_size) == stored_crc;
    }
    kprintf("NVMe: tablica partycji GPT: miejsc %u po %u bajtów od sektora %lu; suma kontrolna nagłówka %s\n",
            entry_count, entry_size, (unsigned long)entries_lba, header_ok ? "zgodna" : "NIEZGODNA");
    if (!header_ok || entry_size != 128 || entry_count == 0 || entry_count > 128) return;

    int shown = 0;
    for (unsigned int n = 0; n < entry_count; n++) {
        if (n % 4 == 0 && nvme_read(entries_lba + n / 4, 1, sector) < 0) { kprintf("NVMe: odczyt wpisów GPT nie powiódł się\n"); return; }
        const unsigned char* e = sector + (n % 4) * 128;
        int used = 0;
        for (int i = 0; i < 16; i++) if (e[i] != 0) used = 1;
        if (!used) continue;
        u64 first = le64(e + 32), last = le64(e + 40);
        char name[37];
        int length = 0;
        for (int i = 0; i < 36; i++) {                                  // Nazwa: 36 znaków po dwa bajty; bierzemy zwykłe litery
            unsigned int ch = e[56 + i * 2] | (e[57 + i * 2] << 8);
            if (ch == 0) break;
            name[length++] = (ch >= 32 && ch < 127) ? (char)ch : '?';
        }
        name[length] = 0;
        kprintf("      partycja %u: %s, od sektora %lu, %lu MB, nazwa \"%s\"\n", n + 1, gpt_kind_name(e), (unsigned long)first,
                (unsigned long)((last - first + 1) / 2048), name);
        shown++;
    }
    if (shown == 0) kprintf("      (wszystkie miejsca puste)\n");
}

// Rozkaz "nvme sektor N": pierwsze 32 bajty wskazanego sektora - do eksperymentów w emulatorze
void nvme_dump_sector(u64 lba) {
    static unsigned char sector[4096];
    if (__sync_lock_test_and_set(&report_busy, 1)) { kprintf("NVMe: dysk czyta właśnie ktoś inny - spróbuj za chwilę\n"); return; }
    int result = nvme_read(lba, 1, sector);
    char hex[100]; int n = 0;
    for (int i = 0; i < 32; i++) n += ksnprintf(hex + n, sizeof(hex) - n, "%02x ", sector[i]);
    __sync_lock_release(&report_busy);
    if (result < 0) { kprintf("[%u] NVMe: odczyt sektora %lu nie powiódł się\n", global_ticks, (unsigned long)lba); return; }
    kprintf("[%u] NVMe: sektor %lu: %s\n", global_ticks, (unsigned long)lba, hex);
}

void nvme_init() {
    nvme_info.present = 0;
    nvme_pci = pci_find_class(0x010802);        // Klasa 1 (pamięć masowa), podklasa 8 (pamięć nieulotna), sposób rozmowy 2 (NVMe)
    if (nvme_pci == 0) { kprintf("NVMe: nie ma takiego kontrolera\n"); return; }
    pci_claim(nvme_pci, "NVMe");

    u64 bar = pci_bar(nvme_pci, 0, 0);
    pci_enable(nvme_pci, 0x06);                 // Dostęp do pamięci + prawo samodzielnego sięgania do RAM-u
    regs = (volatile unsigned char*)vmm_map_device(bar, 0x4000);
    if (regs == 0) { kprintf("NVMe: nie udało się zmapować rejestrów\n"); return; }

    u64 cap = reg64(REG_CAP);
    unsigned int version = reg32(REG_VS);
    unsigned int max_entries = (unsigned int)(cap & 0xFFFF) + 1;
    unsigned int timeout_ms = (unsigned int)((cap >> 24) & 0xFF) * 500;
    doorbell_stride = 4u << ((cap >> 32) & 0xF);
    unsigned int min_page = 12 + (unsigned int)((cap >> 48) & 0xF);
    kprintf("NVMe: kontroler %04x:%04x na magistrali PCI %u:%u.%u, rejestry %p; wersja %u.%u.%u\n", nvme_pci->vendor, nvme_pci->device,
            nvme_pci->bus, nvme_pci->slot, nvme_pci->func, (void*)bar, version >> 16, (version >> 8) & 0xFF, version & 0xFF);
    kprintf("      możliwości: kolejki do %u miejsc, odstęp dzwonków %u bajtów, najmniejsza strona %u KB, na start lub stop do %u ms\n",
            max_entries, doorbell_stride, (1u << min_page) / 1024, timeout_ms);
    if (min_page > 12) { kprintf("NVMe: kontroler wymaga stron większych niż 4 KB - tego nie obsługujemy\n"); return; }
    if (timeout_ms == 0) timeout_ms = 500;

    // 1. STOP. Firmware mogło zostawić kontroler włączony, z własnymi kolejkami. Zmiana adresów kolejek
    //    na pracującym kontrolerze jest zabroniona - najpierw gasimy bit "włącz" i czekamy na "niegotowy".
    reg32_write(REG_CC, reg32(REG_CC) & ~1u);
    if (!wait_ready(0, timeout_ms)) { kprintf("NVMe: kontroler nie zatrzymał się w zapowiedzianym czasie (stan 0x%08x)\n", reg32(REG_CSTS)); return; }

    // 2. Kolejki zarządzania: po jednej stronie pamięci. Adresy mogą być 64-bitowe, ale bierzemy ramki
    //    spod 4 GB - tam, gdzie okno jądra sięga na pewno.
    uptr sq_physical = pmm_alloc_frame_low(), cq_physical = pmm_alloc_frame_low();
    identify_physical = pmm_alloc_frame_low();
    if (!sq_physical || !cq_physical || !identify_physical) { kprintf("NVMe: brak pamięci na kolejki\n"); return; }
    admin_sq = (NvmeCommand*)P2V(sq_physical);
    admin_cq = (volatile NvmeCompletion*)P2V(cq_physical);
    identify_page = (unsigned char*)P2V(identify_physical);
    for (int i = 0; i < 4096; i++) { ((unsigned char*)admin_sq)[i] = 0; ((volatile unsigned char*)admin_cq)[i] = 0; }
    sq_tail = cq_head = 0;
    cq_phase = 1;

    reg32_write(REG_INTMS, 0xFFFFFFFF);                                 // Żadnych przerwań: na tym etapie pytamy sami
    reg32_write(REG_AQA, ((QUEUE_SLOTS - 1) << 16) | (QUEUE_SLOTS - 1));
    reg64_write(REG_ASQ, sq_physical);
    reg64_write(REG_ACQ, cq_physical);

    // 3. START. Rozmiary wpisów podaje się jako wykładniki dwójki: 6 -> 64 bajty (rozkaz), 4 -> 16 bajtów
    //    (pokwitowanie). Rozmiar strony: 0 -> 4 KB. Zestaw rozkazów: 0 -> zwykły ("NVM").
    reg32_write(REG_CC, (4u << 20) | (6u << 16) | (0u << 7) | (0u << 4) | 1u);
    if (!wait_ready(1, timeout_ms)) { kprintf("NVMe: kontroler nie zgłosił gotowości (stan 0x%08x)\n", reg32(REG_CSTS)); return; }

    // 4. PRZEDSTAW SIĘ - pierwszy prawdziwy rozkaz. Jeśli wróci, działa cała droga: kolejka zgłoszeń,
    //    dzwonek, dostęp kontrolera do naszej pamięci, kolejka ukończeń, bit fazy.
    int code = identify(1, 0);
    if (code != 0) { kprintf("NVMe: rozkaz \"przedstaw się\" nie powiódł się (wynik %d)\n", code); return; }
    copy_text(nvme_info.model, identify_page + 24, 40);
    copy_text(nvme_info.firmware, identify_page + 64, 8);
    nvme_info.namespaces = identify_page[516] | (identify_page[517] << 8) | (identify_page[518] << 16) | ((unsigned int)identify_page[519] << 24);
    nvme_info.max_transfer_shift = identify_page[77];
    // Pole NN to NAJWYŻSZY numer przestrzeni nazw, jaki kontroler dopuszcza - nie liczba istniejących
    kprintf("NVMe: model \"%s\", oprogramowanie \"%s\", numery przestrzeni nazw: od 1 do %u\n", nvme_info.model, nvme_info.firmware, nvme_info.namespaces);

    // 5. Pierwsza przestrzeń nazw: ile ma sektorów i jakiego rozmiaru
    code = identify(0, 1);
    if (code != 0) { kprintf("NVMe: przestrzeń nazw nr 1 nie odpowiedziała na pytanie o rozmiar (wynik %d)\n", code); return; }
    u64 sectors = 0;
    for (int i = 7; i >= 0; i--) sectors = (sectors << 8) | identify_page[i];
    unsigned int format = identify_page[26] & 0x0F;                     // Który z opisów formatu obowiązuje
    unsigned int sector_shift = identify_page[128 + format * 4 + 2];    // Rozmiar sektora jako wykładnik dwójki
    nvme_info.sectors = sectors;
    nvme_info.sector_size = sector_shift >= 9 && sector_shift <= 16 ? 1u << sector_shift : 0;
    nvme_info.present = 1;
    kprintf("NVMe: przestrzeń nazw nr 1: %lu sektorów po %u bajtów (%lu MB)\n", (unsigned long)sectors, nvme_info.sector_size,
            (unsigned long)(sectors >> 11) * (nvme_info.sector_size / 512));
    // 6. Kolejki danych i pierwszy odczyt: tablica partycji (rozdział 13.4)
    if (!nvme_io_start()) return;
    kprintf("NVMe: kolejki danych nr 1 założone (po %u miejsc); czytamy, niczego nie zapisujemy\n", QUEUE_SLOTS);
    report_partitions();
}

void nvme_report() {
    if (!nvme_info.present) { kprintf("[%u] NVMe: brak uruchomionego kontrolera\n", global_ticks); return; }
    kprintf("[%u] NVMe: \"%s\" (oprogramowanie \"%s\"), %lu sektorów po %u bajtów\n", global_ticks,
            nvme_info.model, nvme_info.firmware, (unsigned long)nvme_info.sectors, nvme_info.sector_size);
    kprintf("      rozkazów wysłano %u, w tym odczytów udanych %u, nieudanych %u; rozkazu zapisu sterownik nie zna\n",
            (unsigned int)(next_command_id - 1), reads_done, reads_failed);
    if (io_ready) report_partitions();
}
