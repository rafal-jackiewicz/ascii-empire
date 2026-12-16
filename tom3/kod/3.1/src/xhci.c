// --- PLIK: src/xhci.c ---
// Port Dalekomorski: kontroler USB w standardzie xHCI. W tym rozdziale tylko go ODNAJDUJEMY:
// szukamy na magistrali PCI, odwzorowujemy rejestry, przejmujemy od BIOS-u, resetujemy
// i czytamy, co jest wetknięte w porty. Rozmowa z urządzeniami zaczyna się w rozdziale 3.2.

#include "kprintf.h"
#include "timer.h"
#include "pci.h"
#include "vmm.h"
#include "hpet.h"
#include "xhci.h"

int xhci_found = 0;

static int pci_bus, pci_slot, pci_func;
static unsigned int mmio_physical, mmio_size;
static unsigned char interrupt_line;

static volatile XhciCapRegs* cap;                    // Rejestry możliwości (początek obszaru MMIO)
static XhciOpRegs* op;                      // Rejestry operacyjne (początek + CAPLENGTH)
static XhciPortRegs* ports;                 // Rejestry portów (operacyjne + 0x400)
static unsigned int max_ports, max_slots, max_interrupters;
static int bios_owned_at_start = -1;        // -1 = kontroler nie ma rozszerzenia "USB Legacy Support"
static int bios_handed_over = 0;

// Do którego wydania USB należy port: wpisy z rozszerzenia "Supported Protocol"
static unsigned char port_major[XHCI_MAX_PORTS + 1];    // Indeks = numer portu (od 1); 2 = USB 2, 3 = USB 3
static unsigned char port_minor[XHCI_MAX_PORTS + 1];

// Czekanie w pętli. Mamy zegar HPET, więc mierzymy czas naprawdę; bez niego liczymy tyknięcia.
static void wait_ms(unsigned int milliseconds) {
    if (hpet_present) {
        hpet_wait_us(milliseconds * 1000);
    } else {
        unsigned int until = global_ticks + milliseconds / 10 + 1;
        while ((int)(global_ticks - until) < 0) __asm__ volatile("pause");
    }
}

// Szukamy urządzenia klasy 0x0C (magistrale szeregowe), podklasy 0x03 (USB), interfejsu 0x30 (xHCI).
// Inaczej niż przy AHCI zaglądamy także do funkcji 1-7: na prawdziwych płytach kontroler USB
// bywa jedną z kilku funkcji tego samego układu.
static int find_controller() {
    for (int bus = 0; bus < 256; bus++) {
        for (int slot = 0; slot < 32; slot++) {
            if (pci_config_read(bus, slot, 0, 0) == 0xFFFFFFFF) continue;       // Pusty slot
            // Bit 7 rejestru "typ nagłówka" mówi, czy urządzenie ma więcej niż jedną funkcję
            int functions = ((pci_config_read(bus, slot, 0, 0x0C) >> 16) & 0x80) ? 8 : 1;
            for (int func = 0; func < functions; func++) {
                if (pci_config_read(bus, slot, func, 0) == 0xFFFFFFFF) continue;
                unsigned int class_code = pci_config_read(bus, slot, func, 0x08) >> 8;
                if (class_code == 0x0C0330) {
                    pci_bus = bus;
                    pci_slot = slot;
                    pci_func = func;
                    return 1;
                }
            }
        }
    }
    return 0;
}

// JAK DUŻY JEST OBSZAR REJESTRÓW?
// Stara sztuczka magistrali PCI: wpisujemy do rejestru BAR same jedynki i czytamy go z powrotem.
// Bity, których urządzenie nie pozwoliło ustawić, wyznaczają rozmiar. Na czas pomiaru wyłączamy
// urządzeniu dostęp do pamięci - przez chwilę jego "adres" jest bez sensu.
static unsigned int measure_bar0() {
    unsigned int command = pci_config_read(pci_bus, pci_slot, pci_func, 0x04);
    pci_config_write(pci_bus, pci_slot, pci_func, 0x04, command & ~0x03u);

    unsigned int original = pci_config_read(pci_bus, pci_slot, pci_func, 0x10);
    pci_config_write(pci_bus, pci_slot, pci_func, 0x10, 0xFFFFFFFF);
    unsigned int mask = pci_config_read(pci_bus, pci_slot, pci_func, 0x10) & 0xFFFFFFF0;
    pci_config_write(pci_bus, pci_slot, pci_func, 0x10, original);

    pci_config_write(pci_bus, pci_slot, pci_func, 0x04, command);
    return ~mask + 1;                       // Na przykład maska 0xFFFFC000 -> rozmiar 0x4000 (16 KB)
}

// ROZSZERZENIA
// Lista dodatkowych bloków rejestrów. Każdy zaczyna się słowem: numer rozszerzenia (bity 0-7)
// i odległość do następnego (bity 8-15, liczona w słowach 32-bitowych; 0 = koniec listy).
static void walk_extensions() {
    unsigned int offset = (cap->hccparams1 >> 16) * 4;
    while (offset != 0 && offset + 4 <= mmio_size) {
        volatile unsigned int* ext = (volatile unsigned int*)((unsigned int)cap + offset);
        unsigned int header = ext[0];
        unsigned int id = header & 0xFF;

        if (id == 1) {
            // "USB Legacy Support": BIOS obsługuje klawiaturę USB, udając przed systemem starą
            // klawiaturę PS/2. Dopóki on trzyma kontroler, nie wolno nam go ruszać. Prosimy
            // o przekazanie: ustawiamy bit 24 ("system chce") i czekamy, aż zgaśnie bit 16 ("BIOS ma").
            bios_owned_at_start = (header >> 16) & 1;
            ext[0] = header | (1u << 24);
            for (int i = 0; i < 1000 && (ext[0] & (1u << 16)); i++) wait_ms(1);
            bios_handed_over = !(ext[0] & (1u << 16));
            // Drugie słowo steruje przerwaniami SMI, którymi BIOS podglądał kontroler - gasimy je
            // (bity 29-31 to zgłoszenia, kasowane wpisaniem jedynki).
            ext[1] = (ext[1] & 0x000E1FEEu) | 0xE0000000u;
        }

        if (id == 2) {
            // "Supported Protocol": które porty należą do USB 2, a które do USB 3.
            // Jedno fizyczne gniazdo USB 3 to dla kontrolera DWA porty - po jednym na każdą wersję.
            unsigned int major = header >> 24, minor = (header >> 16) & 0xFF;
            unsigned int first = ext[2] & 0xFF, count = (ext[2] >> 8) & 0xFF;
            for (unsigned int port = first; port < first + count && port <= XHCI_MAX_PORTS; port++) {
                port_major[port] = (unsigned char)major;
                port_minor[port] = (unsigned char)minor;
            }
        }

        unsigned int next = (header >> 8) & 0xFF;
        if (next == 0) break;
        offset += next * 4;
    }
}

// ZATRZYMANIE I RESET
// Nie wiemy, w jakim stanie zostawił kontroler BIOS. Zaczynamy więc od czystej karty:
// 1. gasimy bit "pracuj" i czekamy, aż kontroler potwierdzi zatrzymanie,
// 2. ustawiamy bit "reset" i czekamy, aż sam zgaśnie,
// 3. czekamy, aż zgaśnie "jeszcze niegotowy".
static int halt_and_reset() {
    op->usbcmd &= ~XHCI_CMD_RUN;
    for (int i = 0; i < 100 && !(op->usbsts & XHCI_STS_HALTED); i++) wait_ms(1);
    if (!(op->usbsts & XHCI_STS_HALTED)) return 0;

    op->usbcmd |= XHCI_CMD_RESET;
    for (int i = 0; i < 1000 && (op->usbcmd & XHCI_CMD_RESET); i++) wait_ms(1);
    for (int i = 0; i < 1000 && (op->usbsts & XHCI_STS_NOT_READY); i++) wait_ms(1);
    return !(op->usbcmd & XHCI_CMD_RESET) && !(op->usbsts & XHCI_STS_NOT_READY);
}

static const char* speed_name(unsigned int speed) {
    switch (speed) {
        case 1: return "Full (12 Mb/s)";
        case 2: return "Low (1,5 Mb/s)";
        case 3: return "High (480 Mb/s)";
        case 4: return "Super (5 Gb/s)";
        default: return "nieznana";
    }
}

void xhci_report() {
    if (!xhci_found) {
        kprintf("[%u] USB: brak kontrolera xHCI (uruchom QEMU z -device qemu-xhci)\n", global_ticks);
        return;
    }
    kprintf("[%u] USB: kontroler xHCI %u.%u%u na magistrali PCI %d:%d.%d, rejestry %p (%u KB), linia przerwań %u\n",
            global_ticks, XHCI_VERSION(cap) >> 8, (XHCI_VERSION(cap) >> 4) & 0xF, XHCI_VERSION(cap) & 0xF,
            pci_bus, pci_slot, pci_func, mmio_physical, mmio_size / 1024, interrupt_line);
    kprintf("      portów: %u, slotów na urządzenia: %u, źródeł przerwań: %u, adresy %s, konteksty po %u bajty\n",
            max_ports, max_slots, max_interrupters, (cap->hccparams1 & 1) ? "64-bitowe" : "32-bitowe",
            (cap->hccparams1 & 4) ? 64 : 32);
    kprintf("      rejestry operacyjne +0x%x, czasu pracy +0x%x, dzwonki +0x%x; stan: %s\n",
            XHCI_CAPLENGTH(cap), cap->rtsoff & ~0x1Fu, cap->dboff & ~0x3u,
            (op->usbsts & XHCI_STS_HALTED) ? "zatrzymany" : "pracuje");
    if (bios_owned_at_start < 0) kprintf("      BIOS: kontroler nie ma rozszerzenia \"USB Legacy Support\"\n");
    else kprintf("      BIOS: %s\n", !bios_owned_at_start ? "nie korzystał z kontrolera" :
                 bios_handed_over ? "korzystał z kontrolera i oddał go na naszą prośbę" : "NIE oddał kontrolera!");

    int connected = 0;
    for (unsigned int n = 1; n <= max_ports && n <= XHCI_MAX_PORTS; n++) {
        unsigned int portsc = ports[n - 1].portsc;
        if (!(portsc & PORT_CONNECTED)) continue;
        connected++;
        kprintf("      port %2u (USB %u.%u): urządzenie, prędkość %s, %s, PORTSC=0x%08x\n",
                n, port_major[n], port_minor[n] >> 4, speed_name(PORT_SPEED(portsc)),
                (portsc & PORT_ENABLED) ? "włączony" : "jeszcze nie włączony", portsc);
    }
    int usb2 = 0, usb3 = 0;
    for (unsigned int n = 1; n <= max_ports && n <= XHCI_MAX_PORTS; n++) {
        if (port_major[n] == 2) usb2++;
        if (port_major[n] == 3) usb3++;
    }
    kprintf("      portów USB 2: %d, USB 3: %d; zajętych: %d\n", usb2, usb3, connected);
}

void xhci_init() {
    if (!find_controller()) {
        kprintf("USB: nie ma kontrolera xHCI\n");
        return;
    }

    // Rejestr BAR0 (przesunięcie 0x10): adres fizyczny rejestrów. Bity 1-2 równe 10 oznaczają
    // adres 64-bitowy - jego górna połowa leży w BAR1. Nasze jądro sięga tylko do 4 GB.
    unsigned int bar0 = pci_config_read(pci_bus, pci_slot, pci_func, 0x10);
    if (bar0 & 1) {
        kprintf("USB: kontroler xHCI zgłasza porty zamiast pamięci - nie umiem z nim rozmawiać\n");
        return;
    }
    if (((bar0 >> 1) & 3) == 2 && pci_config_read(pci_bus, pci_slot, pci_func, 0x14) != 0) {
        kprintf("USB: rejestry kontrolera xHCI leżą powyżej 4 GB - poza zasięgiem jądra 32-bitowego\n");
        return;
    }
    mmio_physical = bar0 & 0xFFFFFFF0;
    mmio_size = measure_bar0();
    interrupt_line = pci_config_read(pci_bus, pci_slot, pci_func, 0x3C) & 0xFF;
    if (mmio_physical == 0 || mmio_size < 0x1000 || mmio_size > 0x100000) {
        kprintf("USB: dziwny obszar rejestrów kontrolera xHCI (adres %p, rozmiar %u) - rezygnuję\n", mmio_physical, mmio_size);
        return;
    }

    // Dostęp do pamięci (bit 1) i prawo samodzielnego sięgania do RAM-u (bit 2, "Bus Master")
    unsigned int command = pci_config_read(pci_bus, pci_slot, pci_func, 0x04);
    pci_config_write(pci_bus, pci_slot, pci_func, 0x04, command | 0x06);

    cap = (volatile XhciCapRegs*)vmm_map_device(mmio_physical, mmio_size);
    if (cap == 0) {
        kprintf("USB: nie udało się odwzorować rejestrów kontrolera xHCI\n");
        return;
    }
    op = (XhciOpRegs*)((unsigned int)cap + XHCI_CAPLENGTH(cap));
    ports = (XhciPortRegs*)((unsigned int)op + 0x400);
    max_slots = cap->hcsparams1 & 0xFF;
    max_interrupters = (cap->hcsparams1 >> 8) & 0x7FF;
    max_ports = cap->hcsparams1 >> 24;

    walk_extensions();                      // Tu także prosimy BIOS o oddanie kontrolera
    if (bios_owned_at_start == 1 && !bios_handed_over) {
        kprintf("USB: BIOS nie oddał kontrolera xHCI - zostawiam go w spokoju\n");
        return;
    }
    if (!halt_and_reset()) {
        kprintf("USB: kontroler xHCI nie przeszedł resetu (USBCMD=0x%08x, USBSTS=0x%08x)\n", op->usbcmd, op->usbsts);
        return;
    }
    xhci_found = 1;
    xhci_report();
}
