// --- PLIK: src/pci.c ---
// Dostęp do konfiguracji magistrali PCI

#include "io.h"
#include "pci.h"

// ODPYTYWANIE MAGISTRALI PCI
// Konstruujemy skomplikowany adres i odbieramy 32-bitową odpowiedź
unsigned int pci_config_read(unsigned short bus, unsigned short slot, unsigned short func, unsigned char offset) {
    // Magiczna matematyka specyfikacji PCI (przesunięcia bitowe)
    unsigned int address = (unsigned int)((bus << 16) | (slot << 11) | (func << 8) | (offset & 0xFC) | ((unsigned int)0x80000000));
    
    port_dword_out(0xCF8, address);      // Wysyłamy zapytanie do Głównego Skryby (rejestry PCI)
    return port_dword_in(0xCFC);         // Odbieramy odpowiedź
}

// ZAPIS DO KONFIGURACJI PCI
// Bliźniak funkcji pci_config_read - tym razem wkładamy 32-bitową wartość do rejestru.
void pci_config_write(unsigned short bus, unsigned short slot, unsigned short func, unsigned char offset, unsigned int value) {
    unsigned int address = (unsigned int)((bus << 16) | (slot << 11) | (func << 8) | (offset & 0xFC) | ((unsigned int)0x80000000));
    port_dword_out(0xCF8, address);
    port_dword_out(0xCFC, value);
}
