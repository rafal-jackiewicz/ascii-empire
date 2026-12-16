// --- PLIK: include/pci.h ---
// Magistrala PCI: dostęp do rejestrów konfiguracyjnych i Spis Inwentarza - lista wszystkich
// urządzeń, sporządzana raz, przy starcie (rozdział 12.3).
#ifndef PCI_H_INCLUDED
#define PCI_H_INCLUDED

#include "types.h"

unsigned int pci_config_read(unsigned short bus, unsigned short slot, unsigned short func, unsigned char offset);
void pci_config_write(unsigned short bus, unsigned short slot, unsigned short func, unsigned char offset, unsigned int value);

// Jedna pozycja spisu. "Urządzenie" w rozumieniu PCI to trójka: magistrala, gniazdo, FUNKCJA.
// Jeden układ scalony potrafi mieć do ośmiu funkcji - na przykład mostek płyty głównej, w którym
// funkcja 0 to mostek, funkcja 2 kontroler SATA, a funkcja 3 magistrala SMBus.
typedef struct {
    unsigned char bus, slot, func;
    unsigned short vendor, device;          // Producent i model (rejestr 0x00)
    unsigned char class_code;               // Rodzaj: 0x01 pamięć masowa, 0x02 sieć, 0x03 grafika...
    unsigned char subclass;                 // ...dokładniej: 0x01/0x06 = SATA
    unsigned char prog_if;                  // ...i sposób rozmowy: 0x01/0x06/0x01 = AHCI
    unsigned char irq_line;                 // Notatka firmware: która linia przerwań (rejestr 0x3C)
    unsigned char irq_pin;                  // 0 = urządzenie nie używa przerwań, 1-4 = wyprowadzenie A-D
    unsigned char msi;                      // Miejsce struktury MSI w rejestrach (0 = urządzenie jej nie ma)
    unsigned char msix;                     // To samo dla MSI-X
    const char* driver;                     // Kto się urządzeniem zajął (0 = nikt)
} PciDevice;

void pci_scan();                            // Sporządza spis; wołać raz, zanim ruszą sterowniki
int pci_device_count();
PciDevice* pci_device(int index);

// Szukanie w spisie. Urządzenia, którymi ktoś już się zajął, są pomijane.
// class24 = klasa, podklasa i sposób rozmowy sklejone w jedną liczbę, np. 0x010601 (AHCI).
PciDevice* pci_find_class(unsigned int class24);
PciDevice* pci_find_id(unsigned short vendor, const unsigned short* devices, int count);
void pci_claim(PciDevice* device, const char* driver);      // "To moje" - nazwa trafi do raportu

// Adres z rejestru BAR o podanym numerze (0-5). Składa adresy 64-bitowe z dwóch rejestrów.
// *is_io = 1, gdy rejestr podaje numer portu, a nie adres pamięci.
u64 pci_bar(const PciDevice* device, int index, int* is_io);

// Zgoda na pracę: bit 0 = porty, bit 1 = pamięć, bit 2 = samodzielny dostęp do RAM-u (Bus Master)
void pci_enable(const PciDevice* device, unsigned int command_bits);

// Wypisuje spis do dziennika. with_drivers = 1 dodaje kolumnę "sterownik" (rozkaz "sprzet").
void pci_report(int with_drivers);

#endif
