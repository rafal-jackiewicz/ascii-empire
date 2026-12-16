// --- PLIK: include/tiles.h ---
// Gobeliny: mapa i obiekty rysowane z obrazków (kafelków i sprite'ów) zamiast kolorowych kwadratów i liter
#ifndef TILES_H_INCLUDED
#define TILES_H_INCLUDED

// Numery sprite'ów: kolejne kwadraty 16x16 w piątym wierszu atlasu (plik grafika/kafelki.bmp)
#define SPRITE_CAPITAL     0
#define SPRITE_CITY        1
#define SPRITE_SETTLEMENT  2    // Zabarwiany kolorem właściciela
#define SPRITE_SETTLER     3
#define SPRITE_WARRIOR     4
#define SPRITE_BARBARIAN   5
#define SPRITE_EMISSARY    6    // Zabarwiany
#define SPRITE_TOWER       7
#define SPRITE_FLAME       8    // Zabarwiany
#define SPRITE_COIN        9
#define SPRITE_NETWORK     10
#define SPRITE_COUNT       11

extern int tiles_ready;         // 1 = atlas wczytany i ma poprawne wymiary
extern int tiles_enabled;       // 1 = rysujemy obrazkami; 0 = po staremu, kwadratami i literami (klawisz ;)

void tiles_init();              // Wczytuje atlas z pliku /boot/kafelki.bmp
void tiles_toggle();            // Klawisz ; - przełącza między obrazkami a literami
int  tiles_active();            // Czy w tej klatce rysujemy obrazkami?

// Pole terenu. 'tx', 'ty' to współrzędne pola w świecie: z nich wynika, który z dwóch wariantów obrazka wybrać.
void tiles_draw_terrain(int screen_x, int screen_y, int terrain, int season, int tx, int ty);

// Sprite w punkcie ekranu. 'tinted' = 1: szarości sprite'a zabarwiamy kolorem (r, g, b).
void tiles_draw_sprite(int sprite, int screen_x, int screen_y, int tinted, int r, int g, int b);

#endif
