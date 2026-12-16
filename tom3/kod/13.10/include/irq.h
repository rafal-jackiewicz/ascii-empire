// --- PLIK: include/irq.h ---
// Zamykanie drzwi: krótkie wyłączanie przerwań na czas operacji, której nie wolno przerwać
#ifndef IRQ_H_INCLUDED
#define IRQ_H_INCLUDED
#include "types.h"

// Wyłącza przerwania i zwraca POPRZEDNI stan rejestru flag.
// Rozkaz pushf odkłada rejestr EFLAGS na stos; jego bit 9 (IF) mówi, czy przerwania były włączone.
static inline unsigned long irq_save() {
    unsigned long flags;                // Rejestr flag ma szerokość słowa procesora: 32 albo 64 bity
    __asm__ volatile("pushf; pop %0; cli" : "=r" (flags) : : "memory");
    return flags;
}

// Przywraca stan przerwań sprzed irq_save(). Nie włącza ich "na ślepo":
// jeśli były wyłączone już wcześniej, zostaną wyłączone.
static inline void irq_restore(unsigned long flags) {
    __asm__ volatile("push %0; popf" : : "r" (flags) : "memory", "cc");
}

// Rozkaz xchg zamienia miejscami zawartość rejestru i komórki pamięci - i robi to NIEPODZIELNIE:
// żadne przerwanie ani inny procesor nie wciśnie się w środek. Wpisujemy 1 i dostajemy to,
// co było przedtem: 0 znaczy "blokada była wolna, jest nasza".
static inline int atomic_exchange(volatile int* place, int value) {
    __asm__ volatile("xchg %0, %1" : "+r" (value), "+m" (*place));
    return value;
}

// Rozkaz pause: podpowiedź dla procesora "kręcę się w pętli i czekam" - oszczędza prąd
// i nie przeszkadza drugiemu wątkowi tego samego rdzenia
static inline void cpu_pause() { __asm__ volatile("pause"); }

#endif
