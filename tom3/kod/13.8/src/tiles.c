// --- PLIK: src/tiles.c ---
// Gobeliny. Cała grafika gry mieści się w JEDNYM obrazku - atlasie. Zamiast kilkudziesięciu
// plików mamy jeden, podzielony na kwadraty 16x16:
//   wiersze 0-3: teren w czterech porach roku; w wierszu 12 kwadratów = 6 rodzajów terenu po 2 warianty,
//   wiersz 4:    sprite'y (zamek, osadnik, wojownik...).
// Narysowanie pola to skopiowanie właściwego kwadratu atlasu w odpowiednie miejsce brudnopisu.

#include "kprintf.h"
#include "timer.h"
#include "bmp.h"
#include "map.h"
#include "monitor.h"
#include "tiles.h"

#define ATLAS_PATH     "/boot/kafelki.bmp"
#define ATLAS_COLUMNS  12                   // 6 terenów x 2 warianty
#define ATLAS_ROWS     5                    // 4 pory roku + wiersz sprite'ów
#define SPRITE_ROW     4

int tiles_ready = 0;
int tiles_enabled = 1;
static Image atlas;

void tiles_init() {
    if (!image_load_bmp(ATLAS_PATH, &atlas)) {
        kprintf("Gobeliny: brak atlasu - mapa zostaje przy kolorowych kwadratach i literach\n");
        return;
    }
    // Plik się wczytał, ale czy to NASZ atlas? Za mały obrazek oznaczałby czytanie poza nim.
    if (atlas.width < ATLAS_COLUMNS * TILE_SIZE || atlas.height < ATLAS_ROWS * TILE_SIZE) {
        kprintf("Gobeliny: atlas ma %dx%d pikseli, a potrzeba co najmniej %dx%d - nie używam go\n",
                atlas.width, atlas.height, ATLAS_COLUMNS * TILE_SIZE, ATLAS_ROWS * TILE_SIZE);
        image_free(&atlas);
        return;
    }
    tiles_ready = 1;
    kprintf("Gobeliny: atlas %dx%d pikseli = %d kafelków terenu i %d sprite'ów\n", atlas.width, atlas.height,
            ATLAS_COLUMNS * 4, SPRITE_COUNT);
}

int tiles_active() { return tiles_ready && tiles_enabled; }

void tiles_toggle() {
    if (!tiles_ready) {
        kprintf("[%u] Gobeliny: atlas nie został wczytany - nie ma na co przełączyć\n", global_ticks);
        return;
    }
    tiles_enabled = !tiles_enabled;
    kprintf("[%u] Gobeliny: mapa rysowana %s\n", global_ticks, tiles_enabled ? "obrazkami z atlasu" : "po staremu: kwadratami i literami");
    game_message(tiles_enabled ? "Grafika: kafelki z pliku BMP" : "Grafika: kolorowe kwadraty i litery (jak w tomie 2)");
}

void tiles_draw_terrain(int screen_x, int screen_y, int terrain, int season, int tx, int ty) {
    // Dwa warianty tego samego terenu rozkładamy "losowo", ale tak, by to samo pole zawsze dostało
    // ten sam wariant - inaczej mapa migotałaby przy każdym ruchu kamery. Wystarczy prosta
    // funkcja mieszająca współrzędne pola.
    int variant = ((tx * 7 + ty * 13) ^ (tx >> 2) ^ (ty >> 1)) & 1;

    // Pole terenu nie ma przezroczystych pikseli i zawsze mieści się na ekranie (widok to pełne pola),
    // więc kopiujemy je najprostszą pętlą, bez przycinania i bez sprawdzania krycia.
    const Pixel* in = atlas.pixels + (season * TILE_SIZE) * atlas.width + (terrain * 2 + variant) * TILE_SIZE;
    Pixel* out = backbuffer + screen_y * screen_width + screen_x;
    for (int row = 0; row < TILE_SIZE; row++) {
        for (int col = 0; col < TILE_SIZE; col++) out[col] = in[col] & 0x00FFFFFF;
        in += atlas.width;
        out += screen_width;
    }
}

void tiles_draw_sprite(int sprite, int screen_x, int screen_y, int tinted, int r, int g, int b) {
    if (sprite < 0 || sprite >= SPRITE_COUNT) return;
    int sx = sprite * TILE_SIZE, sy = SPRITE_ROW * TILE_SIZE;
    if (tinted) draw_image_part_tinted(&atlas, sx, sy, TILE_SIZE, TILE_SIZE, screen_x, screen_y, r, g, b);
    else        draw_image_part(&atlas, sx, sy, TILE_SIZE, TILE_SIZE, screen_x, screen_y);
}
