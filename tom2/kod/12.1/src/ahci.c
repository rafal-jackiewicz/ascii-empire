// --- PLIK: src/ahci.c ---
// Nowy Magazyn: wykrycie kontrolera AHCI i jego rejestry mapowane w pamięci.
// W tym rozdziale tylko OGLĄDAMY kontroler; czytać i pisać dysk nauczymy się w rozdziale 12.2.

#include "kprintf.h"
#include "timer.h"
#include "pci.h"
#include "vmm.h"
#include "ahci.h"

int ahci_found = 0;
int ahci_disk_port = -1;

static AhciController* hba = 0;         // Rejestry kontrolera widziane pod adresem WIRTUALNYM
static unsigned int abar_physical = 0;  // Ten sam obszar jako adres fizyczny (z rejestru BAR5)
static int pci_bus = 0, pci_slot = 0;
static unsigned int interrupt_line = 0;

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

    // Szukamy portu, do którego podłączony jest dysk
    for (int n = 0; n < 32; n++) {
        if (!(hba->pi & (1u << n))) continue;               // Takiego portu nie ma
        AhciPort* port = port_registers(n);
        int link_up = (port->ssts & 0x0F) == 3;             // DET = 3: urządzenie obecne, łącze działa
        if (link_up && port->sig == AHCI_SIGNATURE_DISK && ahci_disk_port < 0) ahci_disk_port = n;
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
    if (ahci_disk_port >= 0) kprintf("      dysk do pracy: port %d\n", ahci_disk_port);
}
