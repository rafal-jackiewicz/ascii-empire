// --- PLIK: include/smp.h ---
// Rada Wojenna: wiele procesorów (rdzeni) w jednym komputerze
#ifndef SMP_H_INCLUDED
#define SMP_H_INCLUDED

#include "cpu.h"

void smp_init();                // Budzi po kolei wszystkie procesory wymienione w tablicach ACPI
void smp_report();              // Wypisuje stan procesorów (klawisz F12)

// --- Przerwania międzyprocesorowe (plik ipi.c) ---
#define IPI_RESCHED_VECTOR 0xFC         // "Obudź się, jest praca"
#define IPI_TLB_VECTOR     0xFD         // "Zapomnij ten adres"
#define IPI_STOP_VECTOR    0xFE         // "Stój!" (awaria jądra)
extern unsigned int ipi_resched_count, ipi_tlb_count;

void ipi_init();                        // Podpina procedury trzech gońców
void ipi_kick(int cpu);                 // Budzi wskazany procesor
int  tlb_shootdown(uptr address);           // Unieważnia wpis TLB na wszystkich procesorach; 1 = wszyscy potwierdzili
extern volatile unsigned int tlb_pending;   // Bit n = procesor n ma jeszcze coś do unieważnienia
void tlb_poll_slow();
// Wołane w każdej pętli, która czeka z wyłączonymi przerwaniami: "czy ktoś nie ma do mnie prośby?"
static inline void tlb_poll() { if (tlb_pending) tlb_poll_slow(); }
void smp_stop_others();                 // Zatrzymuje pozostałe procesory (przy panice)

extern int smp_spread;                  // 1 = programy użytkownika wolno wykonywać na dowolnym procesorze
void smp_toggle_spread();               // Klawisz V
void tlb_demo_start();                  // Pokaz "Plotka": stary wpis TLB na innym procesorze (klawisz I)
void council_start();                   // Narada strategów: pomiar na programach użytkownika (klawisz E)

void workers_start();           // Rachmistrze: pomiar przyspieszenia (plik workers.c, klawisz C)

#endif
