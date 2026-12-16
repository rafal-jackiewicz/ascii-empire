// --- PLIK: include/palace.h ---
// Pałac w użyciu: okna, z których korzysta sama gra
#ifndef PALACE_H_INCLUDED
#define PALACE_H_INCLUDED

void palace_init();                 // Tworzy okna: "Wątki", "Pole", "Zakończyć?"
void palace_update();               // Raz na klatkę: odbiera kliknięcia w mapę
void palace_draw_selection();       // Ramka wokół wskazanego pola mapy (rysowana pod oknami)

void palace_toggle_threads();       // Klawisz ` - okno z listą wątków
void palace_toggle_orchestra();     // Klawisz Home - okno miksera dźwięku
void palace_ask_quit();             // Klawisz Q - pytanie o zakończenie
int  palace_quit_open();            // 1 = pytanie o zakończenie leży na wierzchu
void palace_confirm_quit();         // "Tak": zapis na dysk i wyłączenie komputera

#endif
