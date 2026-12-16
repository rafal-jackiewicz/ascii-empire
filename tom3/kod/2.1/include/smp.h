// --- PLIK: include/smp.h ---
// Rada Wojenna: wiele procesorów (rdzeni) w jednym komputerze
#ifndef SMP_H_INCLUDED
#define SMP_H_INCLUDED

#define MAX_CPUS 8

extern volatile unsigned int cpus_online;       // Ile procesorów pracuje (razem ze startowym)

void smp_init();                // Budzi po kolei wszystkie procesory wymienione w tablicach ACPI
void smp_report();              // Wypisuje stan procesorów (klawisz F12)

#endif
