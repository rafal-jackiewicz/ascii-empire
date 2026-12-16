// --- PLIK: include/monitor.h ---
// To, co jądro pokazuje o sobie na ekranie gry: lista wątków i komunikaty
#ifndef MONITOR_H_INCLUDED
#define MONITOR_H_INCLUDED

#include "types.h"

int  draw_task_panel(int x, int y);             // Lista wątków rysowana od punktu (x, y); zwraca wysokość

// Komunikat na górze ekranu, widoczny przez 8 sekund. Wolno wołać z dowolnego wątku.
void game_message(const char* format, ...) PRINTF_LIKE(1, 2);
void draw_game_message();

#endif
