// --- PLIK: include/memory.h ---
#ifndef MEMORY_H_INCLUDED
#define MEMORY_H_INCLUDED

#include "multiboot.h"

extern unsigned int total_ram_kb;      // Łączna ilość użytecznej pamięci RAM (w kilobajtach)

// Czyta mapę pamięci od programu rozruchowego i wypisuje ją w dzienniku.
// Zwraca adres końca tego obszaru wolnej pamięci, w którym leży adres 'address'
// (czyli: dokąd wolno nam rosnąć) albo 0, gdy mapy nie ma.
unsigned int memory_map_init(MultibootInfo* mbi, unsigned int address);

#endif
