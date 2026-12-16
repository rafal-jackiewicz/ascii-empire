// --- PLIK: user/pomiar.c ---
// Pomiar: ile kosztuje jedno wejście do jądra i powrót - starą drogą (int 0x80) i nową (syscall).
// Prosimy o najtańszą usługę, jaka istnieje (SYS_TICKS: jądro odczytuje jedną zmienną),
// więc mierzymy niemal wyłącznie samą drogę tam i z powrotem.
#include "ae.h"

#define ROUNDS 200          // Wywołań w jednej serii
#define SERIES 400          // Liczba serii

// Licznik cykli procesora (rozkaz rdtsc wolno wykonywać także w pierścieniu 3)
static unsigned long cycles(void) {
    unsigned int low, high;
    __asm__ volatile("rdtsc" : "=a" (low), "=d" (high));
    return ((unsigned long)high << 32) | low;
}

int main(void) {
    unsigned long best_old = ~0ul, best_new = ~0ul;
    // Wiele KRÓTKICH serii i z każdej drogi bierzemy najlepszą. Seria, w której wypadło przerwanie
    // zegara albo procesor na chwilę zabrano (w maszynie wirtualnej: zabrał go system gospodarza),
    // wychodzi dłuższa i przepada. Najkrótsza seria jest najbliżej prawdziwego kosztu.
    for (int series = 0; series < SERIES; series++) {
        unsigned long start = cycles();
        for (int i = 0; i < ROUNDS; i++) syscall_int80(SYS_TICKS, 0, 0, 0);
        unsigned long middle = cycles();
        for (int i = 0; i < ROUNDS; i++) syscall(SYS_TICKS, 0, 0, 0);
        unsigned long end = cycles();
        if (middle - start < best_old) best_old = middle - start;
        if (end - middle < best_new) best_new = end - middle;
    }
    ae_printf("Pomiar: int 0x80 - %d cykli na wywołanie, syscall - %d cykli na wywołanie",
              (int)(best_old / ROUNDS), (int)(best_new / ROUNDS));
    return 0;
}
