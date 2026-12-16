// --- PLIK: include/units.h ---
// Armia: jednostki gracza żyjące w koszarach (alokator płytowy)
#ifndef UNITS_H_INCLUDED
#define UNITS_H_INCLUDED

// Jednostka na mapie. Wszystkie jednostki tworzą listę jednokierunkową.
typedef struct Unit {
    int x;                          // Pozycja w polach mapy
    int y;
    unsigned char* symbol_bitmap;   // Wygląd
    struct Unit* next;              // Następna jednostka na liście
} Unit;

void units_init();                          // Zakłada koszary dla jednostek
Unit* unit_recruit(int x, int y);           // Nowy wojownik na polu (x, y); 0 = brak pamięci
void units_recruit_horde(int count, int center_x, int center_y);   // Cała horda wokół podanego pola
void units_disband();                       // Rozpuszcza całą armię
void units_wander();                        // Każdy wojownik robi losowy krok
// Walka: wojownik stojący obok pola (x, y) ginie. Zwraca 1, jeśli do walki doszło.
int units_fight_at(int x, int y);
void units_draw();
unsigned int units_count();
unsigned int units_page_count();            // Ile płyt (ramek) zajmują koszary jednostek

unsigned int random_number();               // Liczba pseudolosowa (do wędrówek i rozstawiania)

#endif
