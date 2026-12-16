// --- PLIK: src/msi.c ---
// Listy zamiast Dzwonków: przerwania MSI i MSI-X.
//
// Linia przerwań PCI (INTx) to przewód od urządzenia do układu przerwań. KTÓRE wejście układu
// jest na jego końcu - tego urządzenie nie wie, a my od rozdziału 11.2 tylko zgadujemy (pula linii
// 5, 9, 10 i 11). Na prawdziwych płytach głównych w trybie APIC przewody PCI trafiają zwykle na
// wejścia 16-23 układu I/O APIC, a ich rozkład opisuje tablica ACPI w języku AML, którego nie czytamy.
//
// MSI (Message Signaled Interrupts) omija cały ten kłopot. Urządzenie dostaje od nas dwie liczby:
//     ADRES  0xFEE00000 + (numer Local APIC procesora << 12)
//     DANE   numer wektora przerwania
// i gdy chce zgłosić przerwanie, wykonuje zwykły ZAPIS tych danych pod ten adres - tak samo, jak
// zapisuje dane do pamięci RAM. Pod adresami 0xFEExxxxx nie ma jednak pamięci: zapis przechwytuje
// Local APIC i zamienia na przerwanie o podanym wektorze. Układ I/O APIC nie bierze w tym udziału.
//
// Są dwie odmiany:
//   MSI    - adres i dane leżą w rejestrach konfiguracyjnych PCI urządzenia,
//   MSI-X  - leżą w tabeli w zwykłych rejestrach urządzenia (pamięć wskazana przez jeden z BAR-ów);
//            tabela ma do 2048 wierszy, każdy z własnym wektorem. My używamy jednego wiersza.

#include "msi.h"
#include "idt.h"
#include "vmm.h"
#include "task.h"
#include "kprintf.h"
#include "timer.h"

int msi_forbidden = 0;

extern uptr msi_stub_table[MSI_SLOTS];          // Łapacze z pliku interrupts.asm

static IrqHandler handlers[MSI_SLOTS];
static const char* names[MSI_SLOTS];
static const char* kinds[MSI_SLOTS];            // "MSI" albo "MSI-X"
static PciDevice* owners[MSI_SLOTS];
static unsigned int counts[MSI_SLOTS];

static unsigned int cfg_read(const PciDevice* d, unsigned int offset) { return pci_config_read(d->bus, d->slot, d->func, (unsigned char)offset); }
static void cfg_write(const PciDevice* d, unsigned int offset, unsigned int value) { pci_config_write(d->bus, d->slot, d->func, (unsigned char)offset, value); }

// MSI: struktura w rejestrach konfiguracyjnych, pod adresem d->msi
//   +0  rodzaj (0x05), następna pozycja listy, 16 bitów STEROWANIA:
//         bit 0     włączone
//         bity 4-6  ile wektorów naraz (jako potęga dwójki) - bierzemy 0, czyli jeden
//         bit 7     adres ma 64 bity (wtedy rejestr danych leży 4 bajty dalej)
//   +4  adres wiadomości          (+8: górna połowa adresu, jeśli bit 7)
//   +8 albo +12  dane wiadomości (16 bitów)
static void setup_msi(const PciDevice* d, unsigned int address, unsigned int data) {
    unsigned int head = cfg_read(d, d->msi);
    unsigned int control = head >> 16;
    unsigned int data_offset = d->msi + 8u;
    cfg_write(d, d->msi + 4u, address);
    if (control & 0x80) {
        cfg_write(d, d->msi + 8u, 0);
        data_offset = d->msi + 12u;
    }
    cfg_write(d, data_offset, (cfg_read(d, data_offset) & 0xFFFF0000) | data);
    control = (control & ~0x70u) | 1;
    cfg_write(d, d->msi, (head & 0xFFFF) | (control << 16));
}

// MSI-X: w rejestrach konfiguracyjnych jest tylko "spis treści", pod adresem d->msix
//   +0  rodzaj (0x11), następna pozycja, 16 bitów STEROWANIA:
//         bity 0-10  liczba wierszy tabeli minus 1
//         bit 14     wszystkie wiersze zamaskowane
//         bit 15     włączone
//   +4  gdzie leży tabela: bity 0-2 = numer rejestru BAR, reszta = przesunięcie w jego obszarze
// Wiersz tabeli ma 16 bajtów: adres (dwie połowy), dane, sterowanie (bit 0 = wiersz zamaskowany).
static int setup_msix(const PciDevice* d, unsigned int address, unsigned int data) {
    unsigned int head = cfg_read(d, d->msix);
    unsigned int control = head >> 16;
    unsigned int rows = (control & 0x7FF) + 1;
    unsigned int where = cfg_read(d, d->msix + 4u);
    int is_io = 0;
    u64 bar = pci_bar(d, (int)(where & 7), &is_io);
    if (is_io || bar == 0) return 0;
    volatile unsigned int* table = (volatile unsigned int*)vmm_map_device((uptr)(bar + (where & ~7u)), rows * 16);
    if (table == 0) return 0;

    // Na czas ustawiania: włączone, ale wszystko zamaskowane
    cfg_write(d, d->msix, (head & 0xFFFF) | ((control | 0xC000) << 16));
    for (unsigned int i = 0; i < rows; i++) table[i * 4 + 3] = 1;
    table[0] = address;
    table[1] = 0;
    table[2] = data;
    table[3] = 0;                                   // Wiersz 0 odmaskowany
    cfg_write(d, d->msix, (head & 0xFFFF) | (((control | 0x8000) & ~0x4000u) << 16));
    return 1;
}

static int msi_attach(PciDevice* d, IrqHandler handler, const char* name) {
    if (msi_forbidden || !apic_mode) return 0;      // Wiadomości odbiera Local APIC - bez niego ani rusz
    if (d->msi == 0 && d->msix == 0) return 0;
    int slot = -1;
    for (int i = 0; i < MSI_SLOTS && slot < 0; i++) if (handlers[i] == 0) slot = i;
    if (slot < 0) return 0;

    unsigned int vector = MSI_VECTOR_BASE + (unsigned int)slot;
    unsigned int address = 0xFEE00000 | (lapic_id() << 12);    // Adresat: procesor, który teraz pracuje (startowy)
    unsigned int data = vector;                                 // Bity 8-15 równe zero: zwykłe przerwanie, zboczem

    // Najpierw nasza strona (funkcja i brama w IDT), dopiero potem zgoda po stronie urządzenia
    handlers[slot] = handler;
    names[slot] = name;
    owners[slot] = d;
    set_idt_gate((int)vector, msi_stub_table[slot]);

    if (d->msix != 0 && setup_msix(d, address, data)) kinds[slot] = "MSI-X";
    else if (d->msi != 0) { setup_msi(d, address, data); kinds[slot] = "MSI"; }
    else { handlers[slot] = 0; return 0; }

    // Bit 10 rejestru poleceń PCI: "nie używaj linii". Urządzenie z włączonym MSI i tak nie powinno
    // jej używać, ale lepiej powiedzieć to wprost - linia jest wspólna z innymi.
    pci_enable(d, 0x400);
    return 1;
}

int pci_attach_interrupt(PciDevice* device, IrqHandler handler, const char* name) {
    if (msi_attach(device, handler, name)) return 2;
    return irq_attach(device->irq_line, handler, name) ? 1 : 0;
}

// Wspólna obsługa wektorów 0x40-0x47 (numer miejsca podaje łapacz w asemblerze).
// Inaczej niż na linii wspólnej nie trzeba nikogo pytać "czy to ty?" - wektor ma jednego właściciela.
void msi_irq_c(unsigned int slot) {
    int yield = 0;
    counts[slot]++;
    if (handlers[slot] != 0) yield = handlers[slot]();
    lapic_done();                           // "Obsłużone" - wprost do Local APIC, bez udziału I/O APIC
    if (yield) task_yield();
}

void msi_report() {
    int any = 0;
    for (int i = 0; i < MSI_SLOTS; i++) {
        if (handlers[i] == 0) continue;
        any = 1;
        kprintf("      wiadomości %s: %s (PCI %02x:%02x.%u) -> wektor %u, przerwań: %u\n", kinds[i], names[i],
                owners[i]->bus, owners[i]->slot, owners[i]->func, MSI_VECTOR_BASE + (unsigned int)i, counts[i]);
    }
    if (!any) kprintf("      wiadomości MSI: nikt nie używa%s\n", msi_forbidden ? " (parametr \"nomsi\")" : !apic_mode ? " (stary układ PIC ich nie odbierze)" : "");
}
