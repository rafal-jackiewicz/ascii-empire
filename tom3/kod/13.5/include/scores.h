// --- PLIK: include/scores.h ---
// Herold Światowy: tablica wyników i scenariusze pobierane z serwera WWW
#ifndef SCORES_H_INCLUDED
#define SCORES_H_INCLUDED

void scores_init(void);
void scores_poll(void);                     // Pętla gry, raz na klatkę: pokazuje okno, gdy tablica właśnie przyszła
void scores_set_server(const char* url);    // Rozkaz "serwer http://adres:port"
void scores_fetch(void);                    // Rozkaz "wyniki": pobierz i pokaż tablicę
void scores_submit(void);                   // Rozkaz "zglos": wyślij serwerowi nasz wynik
const char* scores_server(void);            // Rozkaz "serwer" bez adresu: który serwer jest ustawiony
int scores_scenario(const char* name);      // Rozkaz "scenariusz nazwa": pobierz scenariusz na dysk gry; 0 = zła nazwa

#endif
