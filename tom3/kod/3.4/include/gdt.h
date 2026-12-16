// --- PLIK: include/gdt.h ---
// Dwa Stany: tablica GDT z segmentami użytkownika i struktura TSS
#ifndef GDT_H_INCLUDED
#define GDT_H_INCLUDED

// Selektory segmentów. Dwa najmłodsze bity selektora to poziom uprzywilejowania (RPL):
// 0 = jądro (pierścień 0), 3 = użytkownik (pierścień 3). Stąd 0x18 | 3 = 0x1B.
#define KERNEL_CODE_SELECTOR 0x08
#define KERNEL_DATA_SELECTOR 0x10
#define USER_CODE_SELECTOR   0x1B
#define USER_DATA_SELECTOR   0x23
#define TSS_SELECTOR         0x28

void gdt_init();                                    // Buduje nową GDT i wczytuje ją razem z TSS
void tss_set_kernel_stack(int cpu, unsigned int stack_top);  // Którego stosu użyć przy wejściu z pierścienia 3 do jądra

void gdt_load(int cpu);          // Ładuje GDT jądra i TSS procesora 'cpu' na bieżącym procesorze

#endif
