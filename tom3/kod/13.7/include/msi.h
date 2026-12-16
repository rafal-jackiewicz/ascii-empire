// --- PLIK: include/msi.h ---
// Listy zamiast Dzwonków: przerwania MSI i MSI-X (rozdział 12.4).
// Urządzenie nie pociąga za przewód ("linię przerwań"), tylko samo wysyła wiadomość - zapis
// umówionej liczby pod umówiony adres. Adresatem jest Local APIC procesora, a liczba to numer
// wektora. Nie ma linii, więc nie ma pytania, którędy przerwanie przyjdzie.
#ifndef MSI_H_INCLUDED
#define MSI_H_INCLUDED

#include "pci.h"
#include "irqchip.h"

#define MSI_VECTOR_BASE 0x40            // Wektory 0x40-0x47: po jednym na urządzenie
#define MSI_SLOTS       8

extern int msi_forbidden;               // 1 = parametr startowy "nomsi": zostań przy liniach

// Podłącza przerwanie urządzenia PCI najlepszym dostępnym sposobem: MSI-X, MSI, a gdy urządzenie
// ich nie ma (albo pracujemy na starym układzie PIC) - wspólną pulą linii z rozdziału 11.2.
// Zwraca: 2 = wiadomości (MSI albo MSI-X), 1 = linia, 0 = nie udało się wcale.
int pci_attach_interrupt(PciDevice* device, IrqHandler handler, const char* name);

void msi_report();                      // Część raportu spod klawisza F9

#endif
