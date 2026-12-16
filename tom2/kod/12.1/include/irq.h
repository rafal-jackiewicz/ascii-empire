// --- PLIK: include/irq.h ---
// Zamykanie drzwi: krótkie wyłączanie przerwań na czas operacji, której nie wolno przerwać
#ifndef IRQ_H_INCLUDED
#define IRQ_H_INCLUDED

// Wyłącza przerwania i zwraca POPRZEDNI stan rejestru flag.
// Rozkaz pushf odkłada rejestr EFLAGS na stos; jego bit 9 (IF) mówi, czy przerwania były włączone.
static inline unsigned int irq_save() {
    unsigned int flags;
    __asm__ volatile("pushf; pop %0; cli" : "=r" (flags) : : "memory");
    return flags;
}

// Przywraca stan przerwań sprzed irq_save(). Nie włącza ich "na ślepo":
// jeśli były wyłączone już wcześniej, zostaną wyłączone.
static inline void irq_restore(unsigned int flags) {
    __asm__ volatile("push %0; popf" : : "r" (flags) : "memory", "cc");
}

#endif
