// --- PLIK: include/memory.h ---
#ifndef MEMORY_H_INCLUDED
#define MEMORY_H_INCLUDED
#include "types.h"

#include "multiboot.h"

extern unsigned int total_ram_kb;      // Łączna ilość użytecznej pamięci RAM (w kilobajtach)

// Czyta mapę pamięci od programu rozruchowego i wypisuje ją w dzienniku.
// Zwraca 1, gdy mapa istnieje, 0 gdy program rozruchowy jej nie podał.
// (Podziałem pamięci na ramki zajmuje się od rozdziału 4 moduł pmm.c.)
int memory_map_init(MultibootInfo* mbi);

#endif
