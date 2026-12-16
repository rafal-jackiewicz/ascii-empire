// --- PLIK: src/pci.c ---
// Magistrala PCI: rejestry konfiguracyjne i Spis Inwentarza.
//
// Do tej pory każdy sterownik sam przeszukiwał magistralę, a trzy z czterech zaglądały tylko
// do FUNKCJI 0 każdego gniazda. W QEMU to wystarczało: karta sieciowa i kontroler SATA siedziały
// w osobnych gniazdach. Na prawdziwych płytach głównych kontroler SATA jest zwykle jedną z funkcji
// mostka (u Intela np. 00:1f.2 albo 00:17.0) - i taki sterownik by go nie znalazł.
// Teraz magistralę przegląda jedno miejsce, raz, i robi to porządnie.

#include "io.h"
#include "pci.h"
#include "sync.h"
#include "kprintf.h"
#include "timer.h"

// ODPYTYWANIE MAGISTRALI PCI
// Dostęp ma dwa kroki: numer rejestru do portu 0xCF8, wartość z portu 0xCFC. Między nimi nie może
// się wcisnąć nikt inny (drugi procesor albo przerwanie) - stąd blokada.
static Spinlock pci_lock = SPINLOCK_INIT;

unsigned int pci_config_read(unsigned short bus, unsigned short slot, unsigned short func, unsigned char offset) {
    // Adres: bit 31 = "to dostęp do konfiguracji", potem magistrala, gniazdo, funkcja, numer rejestru
    unsigned int address = (unsigned int)((bus << 16) | (slot << 11) | (func << 8) | (offset & 0xFC) | ((unsigned int)0x80000000));
    spin_lock(&pci_lock);
    port_dword_out(0xCF8, address);
    unsigned int value = port_dword_in(0xCFC);
    spin_unlock(&pci_lock);
    return value;
}

void pci_config_write(unsigned short bus, unsigned short slot, unsigned short func, unsigned char offset, unsigned int value) {
    unsigned int address = (unsigned int)((bus << 16) | (slot << 11) | (func << 8) | (offset & 0xFC) | ((unsigned int)0x80000000));
    spin_lock(&pci_lock);
    port_dword_out(0xCF8, address);
    port_dword_out(0xCFC, value);
    spin_unlock(&pci_lock);
}

// =====================================================================
// SPIS INWENTARZA
// =====================================================================
#define PCI_MAX_DEVICES 96

static PciDevice devices[PCI_MAX_DEVICES];
static int device_count = 0;
static int devices_skipped = 0;         // Ile się nie zmieściło w spisie

// LISTA MOŻLIWOŚCI (capabilities). Bit 4 rejestru stanu mówi, że urządzenie ją ma; bajt 0x34
// wskazuje pierwszą pozycję. Każda pozycja zaczyna się dwoma bajtami: rodzaj i miejsce następnej.
// Nas interesują dwa rodzaje: 0x05 (MSI) i 0x11 (MSI-X) - przydadzą się w następnym rozdziale.
static void read_capabilities(PciDevice* d) {
    unsigned int status = pci_config_read(d->bus, d->slot, d->func, 0x04) >> 16;
    if (!(status & 0x10)) return;
    unsigned int offset = pci_config_read(d->bus, d->slot, d->func, 0x34) & 0xFC;
    for (int guard = 0; offset >= 0x40 && guard < 48; guard++) {       // Strażnik: zepsuta lista mogłaby się zapętlić
        unsigned int head = pci_config_read(d->bus, d->slot, d->func, (unsigned char)offset);
        unsigned int kind = head & 0xFF;
        if (kind == 0x05) d->msi = (unsigned char)offset;
        if (kind == 0x11) d->msix = (unsigned char)offset;
        offset = (head >> 8) & 0xFC;
    }
}

static void add_function(int bus, int slot, int func, unsigned int id) {
    if (device_count >= PCI_MAX_DEVICES) { devices_skipped++; return; }
    PciDevice* d = &devices[device_count++];
    d->bus = (unsigned char)bus;
    d->slot = (unsigned char)slot;
    d->func = (unsigned char)func;
    d->vendor = (unsigned short)(id & 0xFFFF);
    d->device = (unsigned short)(id >> 16);
    unsigned int class_word = pci_config_read(bus, slot, func, 0x08);
    d->class_code = (unsigned char)(class_word >> 24);
    d->subclass = (unsigned char)(class_word >> 16);
    d->prog_if = (unsigned char)(class_word >> 8);
    unsigned int irq_word = pci_config_read(bus, slot, func, 0x3C);
    d->irq_line = (unsigned char)irq_word;
    d->irq_pin = (unsigned char)(irq_word >> 8);
    d->msi = d->msix = 0;
    d->driver = 0;
    read_capabilities(d);
}

// Przegląd "na siłę": 256 magistral x 32 gniazda. Pytamy funkcję 0; jeśli gniazdo jest zajęte,
// bit 7 rejestru "rodzaj nagłówka" mówi, czy trzeba zajrzeć także do funkcji 1-7.
void pci_scan() {
    device_count = 0;
    for (int bus = 0; bus < 256; bus++) {
        for (int slot = 0; slot < 32; slot++) {
            unsigned int id = pci_config_read(bus, slot, 0, 0);
            if ((id & 0xFFFF) == 0xFFFF) continue;                      // Puste gniazdo: same jedynki
            add_function(bus, slot, 0, id);
            int multi = (pci_config_read(bus, slot, 0, 0x0C) >> 16) & 0x80;
            for (int func = 1; multi && func < 8; func++) {
                id = pci_config_read(bus, slot, func, 0);
                if ((id & 0xFFFF) != 0xFFFF) add_function(bus, slot, func, id);
            }
        }
    }
}

int pci_device_count() { return device_count; }
PciDevice* pci_device(int index) { return (index >= 0 && index < device_count) ? &devices[index] : 0; }

PciDevice* pci_find_class(unsigned int class24) {
    for (int i = 0; i < device_count; i++) {
        PciDevice* d = &devices[i];
        unsigned int have = ((unsigned int)d->class_code << 16) | ((unsigned int)d->subclass << 8) | d->prog_if;
        if (have == class24 && d->driver == 0) return d;
    }
    return 0;
}

PciDevice* pci_find_id(unsigned short vendor, const unsigned short* ids, int count) {
    for (int i = 0; i < device_count; i++) {
        PciDevice* d = &devices[i];
        if (d->vendor != vendor || d->driver != 0) continue;
        for (int k = 0; k < count; k++)
            if (d->device == ids[k]) return d;
    }
    return 0;
}

void pci_claim(PciDevice* device, const char* driver) { device->driver = driver; }

// Rejestry BAR leżą pod adresami 0x10, 0x14, ... 0x24. Bit 0: port czy pamięć; dla pamięci
// bity 1-2 równe 10 znaczą "adres 64-bitowy, górna połowa w następnym rejestrze".
u64 pci_bar(const PciDevice* d, int index, int* is_io) {
    unsigned char offset = (unsigned char)(0x10 + index * 4);
    unsigned int low = pci_config_read(d->bus, d->slot, d->func, offset);
    if (low & 1) {
        if (is_io) *is_io = 1;
        return low & ~3u;
    }
    if (is_io) *is_io = 0;
    u64 address = low & 0xFFFFFFF0;
    if (((low >> 1) & 3) == 2 && index < 5)
        address |= (u64)pci_config_read(d->bus, d->slot, d->func, (unsigned char)(offset + 4)) << 32;
    return address;
}

void pci_enable(const PciDevice* d, unsigned int command_bits) {
    unsigned int command = pci_config_read(d->bus, d->slot, d->func, 0x04);
    // Górna połowa tego rejestru to rejestr stanu, w którym zapis jedynki KASUJE bit -
    // dlatego zapisujemy tam zera, a nie to, co przeczytaliśmy.
    pci_config_write(d->bus, d->slot, d->func, 0x04, (command & 0xFFFF) | command_bits);
}

// Nazwy rodzajów urządzeń - tylko te, które spotyka się w zwykłym komputerze
static const char* class_name(const PciDevice* d) {
    unsigned int cs = ((unsigned int)d->class_code << 8) | d->subclass;
    switch (cs) {
        case 0x0100: return "kontroler dysków SCSI";
        case 0x0101: return "kontroler dysków IDE";
        case 0x0104: return "kontroler dysków RAID";
        case 0x0106: return d->prog_if == 1 ? "kontroler dysków SATA (AHCI)" : "kontroler dysków SATA";
        case 0x0108: return "dysk NVMe";
        case 0x0200: return "karta sieciowa Ethernet";
        case 0x0280: return "karta sieciowa (inna, np. Wi-Fi)";
        case 0x0300: return "karta graficzna (VGA)";
        case 0x0380: return "karta graficzna (inna)";
        case 0x0401: return "karta dźwiękowa (AC'97)";
        case 0x0403: return "karta dźwiękowa (HD Audio)";
        case 0x0500: return "pamięć RAM (sterowanie)";
        case 0x0580: return "sterowanie pamięcią";
        case 0x0600: return "mostek główny (procesor-PCI)";
        case 0x0601: return "mostek ISA/LPC";
        case 0x0604: return "mostek PCI-PCI";
        case 0x0680: return "mostek (inny)";
        case 0x0700: return "port szeregowy";
        case 0x0780: return "łącze (inne)";
        case 0x0805: return "czytnik kart SD";
        case 0x0880: return "urządzenie systemowe";
        case 0x0C03:
            if (d->prog_if == 0x00) return "kontroler USB 1 (UHCI)";
            if (d->prog_if == 0x10) return "kontroler USB 1 (OHCI)";
            if (d->prog_if == 0x20) return "kontroler USB 2 (EHCI)";
            if (d->prog_if == 0x30) return "kontroler USB 3 (xHCI)";
            return "kontroler USB";
        case 0x0C05: return "magistrala SMBus";
        case 0x0C80: return "magistrala szeregowa (inna)";
        case 0x1180: return "układ pomiarowy";
        default: return 0;
    }
}

// Dopełnia napis spacjami do podanej szerokości. Liczymy ZNAKI, nie bajty: polska litera
// zajmuje w UTF-8 dwa bajty, a na ekranie jedno miejsce (bajty 10xxxxxx to ciąg dalszy znaku).
static void pad(char* out, int size, const char* text, int width) {
    int n = 0, chars = 0;
    for (; text[n] != 0 && n < size - 1; n++) {
        out[n] = text[n];
        if (((unsigned char)text[n] & 0xC0) != 0x80) chars++;
    }
    for (; chars < width && n < size - 1; chars++) out[n++] = ' ';
    out[n] = 0;
}

// with_drivers = 0: sam spis (zaraz po przeglądzie magistrali, zanim ruszy jakikolwiek sterownik);
// with_drivers = 1: z kolumną "kto się urządzeniem zajął" (rozkaz "sprzet")
void pci_report(int with_drivers) {
    kprintf("[%u] Spis Inwentarza: %d urządzeń PCI%s\n", global_ticks, device_count, devices_skipped ? " (spis pełny, reszta pominięta)" : "");
    kprintf("      adres    producent:model  rodzaj                            przerwanie     MSI   %s\n", with_drivers ? "sterownik" : "");
    for (int i = 0; i < device_count; i++) {
        PciDevice* d = &devices[i];
        char text[48], kind[80], irq[32];
        const char* name = class_name(d);
        if (name) ksnprintf(text, sizeof(text), "%s", name);
        else      ksnprintf(text, sizeof(text), "klasa 0x%02x podklasa 0x%02x", d->class_code, d->subclass);
        pad(kind, sizeof(kind), text, 33);
        if (d->irq_pin == 0) ksnprintf(text, sizeof(text), "-");
        else                 ksnprintf(text, sizeof(text), "linia %u, %c", d->irq_line, 'A' + (d->irq_pin - 1) % 4);
        pad(irq, sizeof(irq), text, 14);
        kprintf("      %02x:%02x.%u  %04x:%04x        %s %s %-5s %s\n", d->bus, d->slot, d->func, d->vendor, d->device,
                kind, irq, d->msix ? "MSI-X" : d->msi ? "MSI" : "-", with_drivers ? (d->driver ? d->driver : "-") : "");
    }
}
