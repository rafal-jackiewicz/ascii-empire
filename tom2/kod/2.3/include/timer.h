// --- PLIK: include/timer.h ---
#ifndef TIMER_H_INCLUDED
#define TIMER_H_INCLUDED

extern volatile unsigned int global_ticks;  // Liczba tyknięć zegara od startu systemu

void init_timer(int hz);
void sleep(int ticks);

#endif
