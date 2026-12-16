// --- PLIK: src/ahci.c ---
// Nowy Magazyn: wykrycie kontrolera AHCI i jego rejestry mapowane w pamięci.
// Dane przesyła sam kontroler, wprost do pamięci RAM (DMA), a o końcu pracy zawiadamia przerwaniem.

#include "kprintf.h"
#include "timer.h"
#include "io.h"
#include "pci.h"
#include "pmm.h"
#include "vmm.h"
#include "idt.h"
#include "sync.h"
#include "task.h"
#include "block.h"
#include "ahci.h"

// Bity rejestru sterowania portem (cmd)
#define PORT_CMD_START       0x0001     // ST:  port przetwarza listę poleceń
#define PORT_CMD_FIS_RECEIVE 0x0010     // FRE: port przyjmuje odpowiedzi dysku
#define PORT_CMD_FIS_RUNNING 0x4000     // FR:  (odczyt) przyjmowanie odpowiedzi trwa
#define PORT_CMD_LIST_RUNNING 0x8000    // CR:  (odczyt) przetwarzanie listy trwa

#define PORT_IRQ_DONE  0x00000001       // DHRS: dysk przysłał odpowiedź "skończyłem"
#define PORT_IRQ_PIO   0x00000002       // PSS:  jak wyżej, dla rozkazów starego typu
#define PORT_IRQ_ERROR 0x40000000       // TFES: dysk zgłosił błąd

#define ATA_READ_DMA_EXT  0x25
#define ATA_WRITE_DMA_EXT 0x35
#define ATA_IDENTIFY      0xEC
#define ATA_FLUSH_CACHE_EXT 0xEA

int ahci_found = 0;
int ahci_disk_port = -1;
int ahci_disk_ready = 0;
unsigned int ahci_interrupt_count = 0;
volatile int ahci_use_interrupts = 0;       // Włączymy, gdy przerwanie będzie podłączone

static AhciController* hba = 0;         // Rejestry kontrolera widziane pod adresem WIRTUALNYM
static unsigned int abar_physical = 0;  // Ten sam obszar jako adres fizyczny (z rejestru BAR5)
static int pci_bus = 0, pci_slot = 0;
static unsigned int interrupt_line = 0;

// Pamięć, którą dzielimy z kontrolerem. Kontroler nie zna naszych adresów wirtualnych -
// sięga wprost do RAM-u, więc wszędzie podajemy mu adresy FIZYCZNE. Sami zaglądamy
// do tych samych ramek przez okno jądra (P2V).
static AhciCommandHeader* command_list = 0;     // Lista poleceń portu (32 przegródki)
static AhciCommandTable* command_table = 0;     // Tabela polecenia dla przegródki numer 0
static unsigned int bounce_physical = 0;        // Ramka pośrednia na jeden sektor danych
static unsigned char* bounce = 0;

static Mutex ahci_mutex;                // Jedno polecenie naraz
static Semaphore command_done;          // Podnosi go procedura przerwania
static volatile int waiting_for_interrupt = 0;
static volatile unsigned int last_port_status = 0;
static int unflushed_writes = 0;         // 1 = od ostatniego rozkazu FLUSH coś zapisano
static unsigned int disk_sectors = 0;
static char disk_model[41];

static int identify_disk();
static void connect_interrupt();

// Port numer n: rejestry portów leżą za rejestrami kontrolera, od przesunięcia 0x100
static AhciPort* port_registers(int n) {
    return (AhciPort*)((unsigned int)hba + 0x100 + n * 0x80);
}

// Przeszukuje magistralę PCI w poszukiwaniu urządzenia klasy "pamięć masowa, kontroler SATA,
// interfejs AHCI". Tym razem nie szukamy konkretnego producenta (jak przy karcie sieciowej):
// AHCI to STANDARD, więc jeden sterownik obsłuży kontroler dowolnej firmy.
static int find_controller() {
    for (int bus = 0; bus < 256; bus++) {
        for (int slot = 0; slot < 32; slot++) {
            if (pci_config_read(bus, slot, 0, 0) == 0xFFFFFFFF) continue;      // Pusty slot
            // Rejestr 0x08: klasa (bity 24-31), podklasa (16-23), interfejs (8-15)
            unsigned int class_code = pci_config_read(bus, slot, 0, 0x08) >> 8;
            if (class_code == 0x010601) {       // 0x01 = pamięć masowa, 0x06 = SATA, 0x01 = AHCI
                pci_bus = bus;
                pci_slot = slot;
                return 1;
            }
        }
    }
    return 0;
}

// Zatrzymuje port, podaje mu adresy naszych struktur i uruchamia go na nowo
static int port_start(int n) {
    AhciPort* port = port_registers(n);

    // 1. Stop: gasimy ST i FRE, czekamy, aż kontroler potwierdzi (zgasną CR i FR)
    port->cmd &= ~(PORT_CMD_START | PORT_CMD_FIS_RECEIVE);
    for (int i = 0; i < 1000000 && (port->cmd & (PORT_CMD_LIST_RUNNING | PORT_CMD_FIS_RUNNING)); i++) { }
    if (port->cmd & (PORT_CMD_LIST_RUNNING | PORT_CMD_FIS_RUNNING)) return 0;

    // 2. Trzy ramki pamięci: (a) lista poleceń i miejsce na odpowiedzi dysku,
    //    (b) tabela polecenia, (c) ramka pośrednia na dane jednego sektora
    unsigned int list_physical = pmm_alloc_frame();
    unsigned int table_physical = pmm_alloc_frame();
    bounce_physical = pmm_alloc_frame();
    if (!list_physical || !table_physical || !bounce_physical) return 0;

    command_list = (AhciCommandHeader*)P2V(list_physical);
    command_table = (AhciCommandTable*)P2V(table_physical);
    bounce = (unsigned char*)P2V(bounce_physical);
    for (int i = 0; i < PAGE_SIZE / 4; i++) {
        ((volatile unsigned int*)command_list)[i] = 0;
        ((volatile unsigned int*)command_table)[i] = 0;
    }

    port->clb = list_physical;              // Lista poleceń: pierwszy kilobajt ramki
    port->clbu = 0;
    port->fb = list_physical + 1024;        // Odpowiedzi dysku: 256 bajtów nieco dalej
    port->fbu = 0;
    command_list[0].ctba = table_physical;  // Przegródka 0 zawsze wskazuje tę samą tabelę
    command_list[0].ctbau = 0;

    // 3. Czyścimy stare błędy i zaległe przerwania (zapis jedynki GASI bit)
    port->serr = 0xFFFFFFFF;
    port->is = 0xFFFFFFFF;

    // 4. Start: najpierw odbiór odpowiedzi, potem przetwarzanie poleceń
    port->cmd |= PORT_CMD_FIS_RECEIVE;
    port->cmd |= PORT_CMD_START;
    return 1;
}

// Wydaje dyskowi jedno polecenie i czeka na jego wykonanie.
// To jest serce sterownika - wszystko inne to przygotowania.
static int run_command(unsigned char ata_command, unsigned int lba, unsigned int count,
                       unsigned int physical_buffer, unsigned int bytes, int write) {
    AhciPort* port = port_registers(ahci_disk_port);

    // Czekamy, aż dysk nie będzie zajęty (BSY = 0x80) ani w trakcie przekazywania danych (DRQ = 0x08)
    for (int i = 0; i < 1000000 && (port->tfd & 0x88); i++) { }
    if (port->tfd & 0x88) return 0;

    // 1. "List" do dysku (FIS typu 0x27: od komputera do urządzenia). To te same pola,
    //    które stary sterownik wpisywał po kolei do portów 0x1F2-0x1F7 - tyle że w jednej paczce.
    volatile unsigned char* fis = command_table->cfis;
    for (int i = 0; i < 64; i++) fis[i] = 0;
    fis[0] = 0x27;                              // Typ listu
    fis[1] = 0x80;                              // Bit 7: "to jest rozkaz" (a nie zmiana ustawień)
    fis[2] = ata_command;
    fis[4] = (unsigned char)lba;                // Numer sektora, bity 0-23
    fis[5] = (unsigned char)(lba >> 8);
    fis[6] = (unsigned char)(lba >> 16);
    fis[7] = 0x40;                              // Tryb LBA
    fis[8] = (unsigned char)(lba >> 24);        // Numer sektora, bity 24-31 (LBA48: mamy miejsce aż na 48)
    fis[12] = (unsigned char)count;             // Liczba sektorów
    fis[13] = (unsigned char)(count >> 8);

    // 2. Gdzie leżą dane: jeden obszar pamięci FIZYCZNEJ
    command_table->prdt[0].dba = physical_buffer;
    command_table->prdt[0].dbau = 0;
    command_table->prdt[0].reserved = 0;
    command_table->prdt[0].dbc = bytes ? ((bytes - 1) | 0x80000000) : 0;    // Bit 31: przerwanie po zakończeniu

    // 3. Nagłówek polecenia w przegródce 0
    command_list[0].flags = 5 | (write ? (1 << 6) : 0);         // List ma 5 słów (20 bajtów)
    command_list[0].prdtl = bytes ? 1 : 0;                      // Rozkaz bez danych nie ma obszarów pamięci
    command_list[0].prdbc = 0;

    // 4. Start! Jedynka na bicie 0 rejestru CI: "wykonaj polecenie z przegródki 0".
    //    Od tej chwili kontroler sam rozmawia z dyskiem i sam kopiuje dane do (z) pamięci.
    int ok;
    port->ie = ahci_use_interrupts ? (PORT_IRQ_DONE | PORT_IRQ_PIO | PORT_IRQ_ERROR) : 0;
    if (ahci_use_interrupts) {
        waiting_for_interrupt = 1;
        port->ci = 1;
        sem_down(&command_done);                // Zasypiamy. Procesor dostaje ktoś inny.
        ok = !(last_port_status & PORT_IRQ_ERROR);
    } else {
        port->ci = 1;
        int patience = 100000000;
        while ((port->ci & 1) && !(port->is & PORT_IRQ_ERROR) && --patience > 0) { }   // Pytamy w kółko
        ok = patience > 0 && !(port->is & PORT_IRQ_ERROR);
        port->is = port->is;                    // Gasimy zgłoszenia, których nikt nie odebrał
        hba->is = 1u << ahci_disk_port;
    }
    if (port->tfd & 0x01) ok = 0;               // Bit ERR w stanie dysku
    return ok;
}

// Publiczna wersja: odczyt lub zapis ciągu sektorów pod wskazany adres fizyczny
int ahci_transfer(unsigned int lba, unsigned int count, unsigned int physical_buffer, int write) {
    if (!ahci_disk_ready || count == 0 || count > AHCI_MAX_SECTORS) return 0;
    if (lba + count > disk_sectors) return 0;
    mutex_lock(&ahci_mutex);
    int ok = run_command(write ? ATA_WRITE_DMA_EXT : ATA_READ_DMA_EXT, lba, count, physical_buffer, count * BLOCK_SIZE, write);
    if (write) unflushed_writes = 1;
    mutex_unlock(&ahci_mutex);
    return ok;
}

// Rozkaz IDENTIFY: dysk przysyła 512 bajtów opisu samego siebie
static int identify_disk() {
    if (!run_command(ATA_IDENTIFY, 0, 0, bounce_physical, BLOCK_SIZE, 0)) return 0;
    unsigned short* words = (unsigned short*)bounce;

    // Słowa 27-46: nazwa modelu. Każda para liter jest zapisana "na odwrót".
    for (int i = 0; i < 20; i++) {
        disk_model[i * 2] = (char)(words[27 + i] >> 8);
        disk_model[i * 2 + 1] = (char)(words[27 + i] & 0xFF);
    }
    disk_model[40] = 0;
    for (int i = 39; i >= 0 && disk_model[i] == ' '; i--) disk_model[i] = 0;   // Obcinamy spacje z końca

    // Słowa 100-101: liczba sektorów (dolne 32 bity z 48)
    disk_sectors = words[100] | ((unsigned int)words[101] << 16);
    return disk_sectors != 0;
}

// PRZERWANIE KONTROLERA: "skończyłem!"
void ahci_handler_c() {
    int woken = 0;
    if (hba != 0 && ahci_disk_port >= 0 && (hba->is & (1u << ahci_disk_port))) {
        AhciPort* port = port_registers(ahci_disk_port);
        unsigned int status = port->is;
        port->is = status;                      // Gasimy przyczyny w porcie (zapis jedynek)...
        hba->is = 1u << ahci_disk_port;         // ...a potem zgłoszenie portu w kontrolerze
        ahci_interrupt_count++;
        if (waiting_for_interrupt && (status & (PORT_IRQ_DONE | PORT_IRQ_PIO | PORT_IRQ_ERROR))) {
            waiting_for_interrupt = 0;
            last_port_status = status;
            sem_up(&command_done);              // Budzimy wątek, który czeka na dysk
            woken = 1;
        }
    }
    if (interrupt_line >= 8) port_byte_out(0xA0, 0x20);     // "Obsłużone": linie 8-15 należą do drugiego układu PIC,
    port_byte_out(0x20, 0x20);                  // a pierwszemu potwierdzamy zawsze

    // Samo obudzenie to za mało: obudzony wątek jest "gotowy", ale procesor dostałby dopiero
    // przy najbliższym przełączeniu wątków - nawet 20 ms później (cały przydział czasu). Dysk odpowiada
    // w ułamku milisekundy, więc bez tej linijki każdy sektor kosztowałby dwa tyknięcia zegara.
    // (Sprawdź sam: make EXTRA=-DAHCI_LAZY_WAKE i klawisz F6.)
#ifndef AHCI_LAZY_WAKE
    if (woken) task_yield();
#endif
}

// Podłącza przerwanie kontrolera: brama w IDT, odblokowanie linii, zgoda po stronie urządzenia
static void connect_interrupt() {
    extern void isr_ahci();
    set_idt_gate(0x20 + interrupt_line, (unsigned int)isr_ahci);    // IRQ 11 to u nas wektor 43

    AhciPort* port = port_registers(ahci_disk_port);
    port->is = 0xFFFFFFFF;
    port->ie = PORT_IRQ_DONE | PORT_IRQ_PIO | PORT_IRQ_ERROR;       // Te zdarzenia mają budzić procesor
    hba->is = 0xFFFFFFFF;
    hba->ghc |= 0x02;                                               // Bit 1 (IE): kontroler może zgłaszać przerwania

    // Zdejmujemy maskę z linii w układzie PIC (linie 8-15 należą do drugiego układu)
    if (interrupt_line < 8) port_byte_out(0x21, port_byte_in(0x21) & ~(1 << interrupt_line));
    else                    port_byte_out(0xA1, port_byte_in(0xA1) & ~(1 << (interrupt_line - 8)));
}

// --- Nowy Magazynier jako urządzenie blokowe ---
// System plików podaje nam bufor pod adresem WIRTUALNYM (często ze sterty), a kontroler rozumie
// tylko adresy fizyczne. Dlatego pojedynczy sektor przechodzi przez ramkę pośrednią.
static int ahci_block_read(unsigned int lba, void* buffer) {
    if (!ahci_disk_ready || lba >= disk_sectors) return 0;
    mutex_lock(&ahci_mutex);
    int ok = run_command(ATA_READ_DMA_EXT, lba, 1, bounce_physical, BLOCK_SIZE, 0);
    if (ok) for (int i = 0; i < BLOCK_SIZE; i++) ((unsigned char*)buffer)[i] = bounce[i];
    mutex_unlock(&ahci_mutex);
    return ok;
}

static int ahci_block_write(unsigned int lba, const void* buffer) {
    if (!ahci_disk_ready || lba >= disk_sectors) return 0;
    mutex_lock(&ahci_mutex);
    for (int i = 0; i < BLOCK_SIZE; i++) bounce[i] = ((const unsigned char*)buffer)[i];
    int ok = run_command(ATA_WRITE_DMA_EXT, lba, 1, bounce_physical, BLOCK_SIZE, 1);
    unflushed_writes = 1;
    mutex_unlock(&ahci_mutex);
    return ok;
}

// Dysk potwierdza zapis, gdy tylko dane znajdą się w JEGO podręcznym schowku. Ten rozkaz
// każe mu przenieść je na trwały nośnik. Wysyłamy go tylko wtedy, gdy było co zapisywać.
static int ahci_block_flush() {
    if (!ahci_disk_ready) return 0;
    mutex_lock(&ahci_mutex);
    int ok = 1;
    if (unflushed_writes) {
        ok = run_command(ATA_FLUSH_CACHE_EXT, 0, 0, 0, 0, 0);
        if (ok) unflushed_writes = 0;
    }
    mutex_unlock(&ahci_mutex);
    return ok;
}

BlockDevice ahci_device = { "AHCI (DMA)", ahci_block_read, ahci_block_write, ahci_block_flush };

void ahci_init() {
    if (!find_controller()) {
        kprintf("AHCI: nie ma takiego kontrolera\n");
        return;
    }

    // Rejestr BAR5 (przesunięcie 0x24) podaje adres FIZYCZNY rejestrów kontrolera.
    // Dolne bity to flagi; adres zaczyna się od bitu 4.
    abar_physical = pci_config_read(pci_bus, pci_slot, 0, 0x24) & 0xFFFFFFF0;
    interrupt_line = pci_config_read(pci_bus, pci_slot, 0, 0x3C) & 0xFF;

    // Pozwalamy urządzeniu odpowiadać na dostępy do pamięci (bit 1) i samodzielnie
    // sięgać do RAM-u (bit 2, "Bus Master") - to drugie przyda się w rozdziale 12.2
    unsigned int command = pci_config_read(pci_bus, pci_slot, 0, 0x04);
    pci_config_write(pci_bus, pci_slot, 0, 0x04, command | 0x06);

    // Ten adres fizyczny nie jest pamięcią RAM i nie ma go w naszym "oknie". Żeby po niego
    // sięgnąć, musimy dać mu adres wirtualny - tak jak buforowi ramki w rozdziale 5.2.
    hba = (AhciController*)vmm_map_device(abar_physical, 0x1000);
    if (hba == 0) {
        kprintf("AHCI: nie udało się odwzorować rejestrów kontrolera\n");
        return;
    }

    hba->ghc |= 0x80000000;             // Bit 31 (AE): "mów do mnie w języku AHCI"
    ahci_found = 1;
    mutex_init(&ahci_mutex, "dysk AHCI");
    sem_init(&command_done, 0);

    // Szukamy portu, do którego podłączony jest dysk
    for (int n = 0; n < 32; n++) {
        if (!(hba->pi & (1u << n))) continue;               // Takiego portu nie ma
        AhciPort* port = port_registers(n);
        int link_up = (port->ssts & 0x0F) == 3;             // DET = 3: urządzenie obecne, łącze działa
        if (link_up && port->sig == AHCI_SIGNATURE_DISK && ahci_disk_port < 0) ahci_disk_port = n;
    }

    if (ahci_disk_port >= 0 && port_start(ahci_disk_port)) {
        // Pierwsza rozmowa z dyskiem - jeszcze bez przerwań, po staremu: wydaj polecenie i pytaj
        if (identify_disk()) {
            ahci_disk_ready = 1;
            connect_interrupt();
            ahci_use_interrupts = 1;
        }
    }
    ahci_report();
}

void ahci_report() {
    if (!ahci_found) {
        kprintf("[%u] AHCI: brak kontrolera\n", global_ticks);
        return;
    }
    unsigned int version = hba->vs;
    unsigned int capabilities = hba->cap;
    kprintf("[%u] AHCI: kontroler na magistrali PCI %d:%d, przerwanie IRQ %u\n", global_ticks, pci_bus, pci_slot, interrupt_line);
    kprintf("      rejestry pod adresem fizycznym %p, widziane pod wirtualnym %p\n", abar_physical, hba);
    kprintf("      wersja standardu %u.%u, liczba portów %u, poleceń naraz na port %u, adresy 64-bitowe: %s\n",
            version >> 16, (version >> 8) & 0xFF,
            (capabilities & 0x1F) + 1, ((capabilities >> 8) & 0x1F) + 1, (capabilities >> 31) ? "tak" : "nie");

    for (int n = 0; n < 32; n++) {
        if (!(hba->pi & (1u << n))) continue;
        AhciPort* port = port_registers(n);
        unsigned int status = port->ssts;
        unsigned int detection = status & 0x0F, speed = (status >> 4) & 0x0F;
        const char* what = "nic nie podłączono";
        if (detection == 3) {
            if (port->sig == AHCI_SIGNATURE_DISK) what = "DYSK SATA";
            else if (port->sig == AHCI_SIGNATURE_ATAPI) what = "napęd optyczny";
            else what = "nieznane urządzenie";
        }
        if (detection == 3) kprintf("      port %d: %s (sygnatura %p, łącze generacji %u)\n", n, what, port->sig, speed);
        else                kprintf("      port %d: %s\n", n, what);
    }
    if (ahci_disk_ready) {
        kprintf("      dysk do pracy: port %d, model \"%s\", %u sektorów (%u MB)\n", ahci_disk_port, disk_model, disk_sectors, disk_sectors / 2048);
        kprintf("      tryb: %s, przerwań dotąd: %u\n", ahci_use_interrupts ? "przerwania (wątek śpi)" : "odpytywanie (wątek czeka w pętli)", ahci_interrupt_count);
    }
}
