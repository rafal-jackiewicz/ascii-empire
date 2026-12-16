// --- PLIK: include/smp.h ---
// Rada Wojenna: wiele procesorów (rdzeni) w jednym komputerze
#ifndef SMP_H_INCLUDED
#define SMP_H_INCLUDED

#include "cpu.h"

void smp_init();                // Budzi po kolei wszystkie procesory wymienione w tablicach ACPI
void smp_report();              // Wypisuje stan procesorów (klawisz F12)

void workers_start();           // Rachmistrze: pomiar przyspieszenia (plik workers.c, klawisz C)

#endif
