// --- PLIK: include/bootinfo.h ---
// Jądrowa strona Listu Polecającego: jedna kopia informacji startowych, wspólna dla całego jądra
#ifndef BOOTINFO_H_INCLUDED
#define BOOTINFO_H_INCLUDED

#include "boot.h"
#include "multiboot.h"

extern BootInfo boot_info;      // Wypełniana raz, na samym początku funkcji main

// Start z GRUB-a: przepisuje strukturę Multiboot na nasz format. 0 = czegoś ważnego brakuje.
int boot_from_multiboot(const MultibootInfo* mbi);
// Start z naszego programu ładującego: kopiuje jego list do pamięci jądra. 0 = list jest uszkodzony.
int boot_from_loader(const BootInfo* info);

const char* boot_memory_type_name(unsigned int type);

#endif
