// --- PLIK: include/modules.h ---
// Moduły: pliki, które GRUB wczytał do pamięci razem z jądrem (u nas: programy użytkownika)
#ifndef MODULES_H_INCLUDED
#define MODULES_H_INCLUDED

#include "multiboot.h"

typedef struct {
    char name[24];                  // Nazwa programu (słowo dopisane za nazwą pliku w grub.cfg)
    const unsigned char* data;      // Gdzie plik leży w pamięci (adres wirtualny)
    unsigned int size;              // Ile ma bajtów
} Module;

void modules_init(MultibootInfo* mbi);          // Spisuje moduły podane przez GRUB
const Module* module_find(const char* name);    // Szuka modułu po nazwie; 0 = nie ma takiego
const Module* module_at(int index);             // Moduł o podanym numerze; 0 = nie ma tylu

#endif
