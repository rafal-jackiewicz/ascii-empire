// --- PLIK: include/timer.h ---
#ifndef TIMER_H_INCLUDED
#define TIMER_H_INCLUDED

extern volatile unsigned int global_ticks;  // Liczba tyknięć zegara od startu systemu

void init_timer(int hz);
void sleep(int ticks);

// Stoper: stopwatch_ms(t) podaje, ile milisekund minęło od chwili t = read_cycle_counter()
void stopwatch_calibrate();
unsigned int stopwatch_ms(unsigned long long since);

void clocks_report();       // Raport o zegarach i sprawdzian dokładności (klawisz F10)

#endif
