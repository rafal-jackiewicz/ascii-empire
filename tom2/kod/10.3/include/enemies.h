// --- PLIK: include/enemies.h ---
// Najeźdźcy: Barbarzyńcy i ich "myślenie" - w pętli gry albo w osobnym wątku
#ifndef ENEMIES_H_INCLUDED
#define ENEMIES_H_INCLUDED

#define MAX_ENEMIES 8

void enemies_init();            // Pierwszy Barbarzyńca + wątek "myśliciel"
void enemies_invade();          // Najazd: zapełnia wszystkie wolne miejsca nowymi Barbarzyńcami
void enemies_update();          // Woła pętla gry co klatkę: ruch i walka
void enemies_draw();

void ai_toggle_mode();          // Przełącza: A* liczony w wątku / w pętli gry
int ai_is_threaded();           // 1 = liczy osobny wątek
unsigned int ai_round_ms();     // Ile trwało ostatnie przeliczenie dróg wszystkich Barbarzyńców

#endif
