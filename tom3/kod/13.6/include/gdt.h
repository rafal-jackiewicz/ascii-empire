// --- PLIK: include/gdt.h ---
// Dwa Stany: tablica GDT z segmentami użytkownika i struktura TSS
#ifndef GDT_H_INCLUDED
#define GDT_H_INCLUDED

#include "types.h"

// Selektory segmentów. Dwa najmłodsze bity selektora to poziom uprzywilejowania (RPL):
// 0 = jądro (pierścień 0), 3 = użytkownik (pierścień 3). Stąd 0x20 | 3 = 0x23.
// W 64 bitach dane użytkownika stoją PRZED kodem (wyjaśnienie w gdt.c).
#define KERNEL_CODE_SELECTOR 0x08
#define KERNEL_DATA_SELECTOR 0x10
#define USER_CODE_SELECTOR   0x23
#define USER_DATA_SELECTOR   0x1B
#define TSS_SELECTOR         0x28

void gdt_init();                                    // Buduje nową GDT i wczytuje ją razem z TSS
void tss_set_kernel_stack(int cpu, uptr stack_top);  // Którego stosu użyć przy wejściu z pierścienia 3 do jądra

void gdt_load(int cpu);          // Ładuje GDT jądra i TSS procesora 'cpu' na bieżącym procesorze

#endif
