// --- PLIK: include/cpu.h ---
// Dane per-procesor: wszystko, czego każdy procesor (rdzeń) potrzebuje we własnym egzemplarzu
#ifndef CPU_H_INCLUDED
#define CPU_H_INCLUDED

#include "task.h"

#define MAX_CPUS 16         // Do rozdziału 12.6 było 8; laptop z rozdziału 12.6 ma 12 wątków procesora

typedef struct {
    int online;                 // 1 = ten procesor pracuje i bierze udział w planowaniu
    unsigned int apic_id;       // Numer jego Local APIC
    Task* current;              // Wątek, który TEN procesor właśnie wykonuje
    Task* idle;                 // Jego własny wątek bezczynności
    int slice_left;             // Ile tyknięć zostało bieżącemu wątkowi na tym procesorze
} Cpu;

extern Cpu cpus[MAX_CPUS];
extern volatile unsigned int cpus_online;       // Ile procesorów pracuje (razem ze startowym)

// Numer procesora, który wykonuje ten kod (0 = startowy). UWAGA: wynik ma sens tylko przy
// WYŁĄCZONYCH przerwaniach - inaczej planista może nas w każdej chwili przenieść na inny procesor.
int cpu_index();
void cpu_register(int index, unsigned int apic_id);     // "Local APIC o tym numerze to procesor nr index"

#endif
