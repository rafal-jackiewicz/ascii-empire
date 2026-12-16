// --- PLIK: include/pci.h ---
#ifndef PCI_H_INCLUDED
#define PCI_H_INCLUDED

unsigned int pci_config_read(unsigned short bus, unsigned short slot, unsigned short func, unsigned char offset);
void pci_config_write(unsigned short bus, unsigned short slot, unsigned short func, unsigned char offset, unsigned int value);

#endif
