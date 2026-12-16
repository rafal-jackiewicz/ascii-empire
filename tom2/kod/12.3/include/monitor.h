// --- PLIK: include/monitor.h ---
// To, co jądro pokazuje o sobie na ekranie gry: lista wątków i komunikaty
#ifndef MONITOR_H_INCLUDED
#define MONITOR_H_INCLUDED

void draw_task_panel();                         // Lista wątków w lewym górnym rogu

// Komunikat na górze ekranu, widoczny przez 8 sekund. Wolno wołać z dowolnego wątku.
void game_message(const char* format, ...);
void draw_game_message();

#endif
