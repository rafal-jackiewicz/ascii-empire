// --- PLIK: include/memory.h ---
#ifndef MEMORY_H_INCLUDED
#define MEMORY_H_INCLUDED
#include "types.h"


extern unsigned int total_ram_kb;      // Łączna ilość użytecznej pamięci RAM (w kilobajtach)

// Czyta mapę pamięci od programu rozruchowego i wypisuje ją w dzienniku.
// (Podziałem pamięci na ramki zajmuje się od rozdziału 4 moduł pmm.c.)
void memory_map_report();      // Wypisuje mapę pamięci i liczy wolny RAM

#endif
