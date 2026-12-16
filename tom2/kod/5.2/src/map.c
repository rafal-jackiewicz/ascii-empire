// --- PLIK: src/map.c ---
// Wielka Mapa: świat 1024x1024 pola, kamera i miniatura

#include "io.h"
#include "screen.h"
#include "text.h"
#include "kprintf.h"
#include "panic.h"
#include "pmm.h"
#include "vmm.h"
#include "mouse.h"
#include "timer.h"
#include "map.h"

int camera_x = 0, camera_y = 0;

// Cały świat: 32 x 32 regiony, każdy w osobnej ramce pamięci, razem 4 MB
static Tile* world = 0;

// Środek "Ziemi Ojczystej": okolica, w której zawsze jest ląd (tu stoi Stolica)
#define HOME_X 520
#define HOME_Y 500

// Wygląd terenu: kolor tła, znak ASCII i kolor znaku
typedef struct {
    unsigned char r, g, b;      // Kolor pola
    char sign;                  // Znak rysowany na polu (0 = brak)
    unsigned char sr, sg, sb;   // Kolor znaku
} TerrainLook;

static const TerrainLook terrain_look[6] = {
    {   0,  50, 200,  0,     0,   0,   0 },   // T_OCEAN
    { 214, 196, 130,  0,     0,   0,   0 },   // T_SAND
    { LAND_R, LAND_G, LAND_B, 0, 0, 0, 0 },   // T_GRASS
    {  24, 100,  44, '^',   90, 180,  90 },   // T_FOREST
    { 120, 130,  70, 'n',  190, 200, 120 },   // T_HILLS
    { 120, 120, 120, 'A',  235, 235, 235 },   // T_MOUNTAIN
};

// ---------------------------------------------------------------------
// ADRESOWANIE PÓL
// Pola jednego regionu leżą w pamięci obok siebie (to ważne: region = ramka).
// Adres pola = początek świata + numer regionu * 1024 pola + numer pola w regionie.
// ---------------------------------------------------------------------
Tile* tile_at(int tx, int ty) {
    int region = (ty / REGION_TILES) * WORLD_REGIONS + (tx / REGION_TILES);
    int inside = (ty % REGION_TILES) * REGION_TILES + (tx % REGION_TILES);
    return &world[region * (REGION_TILES * REGION_TILES) + inside];
}

int is_walkable(int tx, int ty) {
    if (tx < 0 || tx >= WORLD_TILES || ty < 0 || ty >= WORLD_TILES) return 0;   // Krawędź świata
    unsigned char terrain = tile_at(tx, ty)->terrain;
    return terrain != T_OCEAN && terrain != T_MOUNTAIN;
}

// ---------------------------------------------------------------------
// GENERATOR TERENU
// Gotowej mapy nie wczytujemy z dysku - WYLICZAMY ją. Ta sama para
// współrzędnych zawsze daje ten sam wynik - świat jest za każdym razem identyczny.
// ---------------------------------------------------------------------

// "Mieszarka": z dwóch współrzędnych robi liczbę 0-255, która wygląda na losową
static int mix(int x, int y, unsigned int seed) {
    unsigned int h = (unsigned int)x * 374761393u + (unsigned int)y * 668265263u + seed * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return (int)((h ^ (h >> 16)) & 0xFF);
}

// Łagodny szum: losujemy wysokość tylko w węzłach siatki o oczku 'cell' pól,
// a pomiędzy węzłami przechodzimy płynnie od jednej wartości do drugiej.
static int smooth_noise(int x, int y, int cell, unsigned int seed) {
    int cx = x / cell, cy = y / cell;       // Który węzeł siatki
    int fx = x % cell, fy = y % cell;       // Jak daleko od niego jesteśmy
    int a = mix(cx, cy, seed),     b = mix(cx + 1, cy, seed);
    int c = mix(cx, cy + 1, seed), d = mix(cx + 1, cy + 1, seed);
    int top    = a + (b - a) * fx / cell;
    int bottom = c + (d - c) * fx / cell;
    return top + (bottom - top) * fy / cell;
}

static unsigned char generate_terrain(int tx, int ty) {
    // Trzy warstwy szumu: kontynenty (oczko 64), zatoki (16) i poszarpane brzegi (4)
    int height = (4 * smooth_noise(tx, ty, 64, 1) + 2 * smooth_noise(tx, ty, 16, 2) + smooth_noise(tx, ty, 4, 3)) / 7;

    // Ziemia Ojczysta: w promieniu 28 pól od Stolicy zawsze jest łagodny ląd,
    // a dalej (do 48 pól) teren stopniowo wraca do tego, co wyliczył szum.
    int dx = tx - HOME_X, dy = ty - HOME_Y;
    int distance_squared = dx * dx + dy * dy;
    if (distance_squared < 48 * 48) {
        height += (48 * 48 - distance_squared) * 60 / (48 * 48);
        if (distance_squared < 28 * 28) {
            if (height < 135) height = 135;
            if (height > 175) height = 175;
        }
    }

    if (height < 118) return T_OCEAN;
    if (height < 126) return T_SAND;
    if (height < 180) return smooth_noise(tx, ty, 8, 4) > 150 ? T_FOREST : T_GRASS;
    if (height < 196) return T_HILLS;
    return T_MOUNTAIN;
}

void world_init() {
    unsigned int tiles = WORLD_TILES * WORLD_TILES;
    unsigned int frames = tiles * sizeof(Tile) / PAGE_SIZE;         // 1024 ramki = 4 MB

    unsigned int world_physical = pmm_alloc_frames(frames);
    if (world_physical == 0) panic("Za mało pamięci RAM na mapę świata (potrzeba 4 MB)");
    world = (Tile*)P2V(world_physical);

    unsigned int start_tick = global_ticks;
    unsigned int land = 0;
    for (int ty = 0; ty < WORLD_TILES; ty++) {
        for (int tx = 0; tx < WORLD_TILES; tx++) {
            Tile* tile = tile_at(tx, ty);
            tile->terrain = generate_terrain(tx, ty);
            tile->owner = 0;
            tile->building = 0;
            tile->reserved = 0;
            if (tile->terrain != T_OCEAN) land++;
        }
    }
    kprintf("Mapa: %dx%d pól, %u ramek (%u KB) pod adresem %p, ląd zajmuje %u%%, generowanie trwało %u ms\n",
            WORLD_TILES, WORLD_TILES, frames, frames * 4, world, land / (tiles / 100),
            (global_ticks - start_tick) * 10);

    // Kamera startuje tak, by Stolica była na środku ekranu
    camera_x = HOME_X - VIEW_TILES_X / 2;
    camera_y = HOME_Y - VIEW_TILES_Y / 2;
}

// ---------------------------------------------------------------------
// KAMERA
// ---------------------------------------------------------------------
void camera_move(int dx, int dy) {
    camera_x += dx;
    camera_y += dy;
    if (camera_x < 0) camera_x = 0;
    if (camera_y < 0) camera_y = 0;
    if (camera_x > WORLD_TILES - VIEW_TILES_X) camera_x = WORLD_TILES - VIEW_TILES_X;
    if (camera_y > WORLD_TILES - VIEW_TILES_Y) camera_y = WORLD_TILES - VIEW_TILES_Y;
}

// Kursor myszy dosunięty do krawędzi ekranu przewija mapę (2 pola na każde tyknięcie zegara)
void camera_follow_mouse() {
    static unsigned int last_scroll_tick = 0;
    if (global_ticks == last_scroll_tick) return;
    last_scroll_tick = global_ticks;

    if (mouse_x <= 4)             camera_move(-2, 0);
    if (mouse_x >= SCREEN_W - 12) camera_move(2, 0);
    if (mouse_y <= 4)             camera_move(0, -2);
    if (mouse_y >= SCREEN_H - 20) camera_move(0, 2);
}

// Jeśli pole wyszło poza ekran (z marginesem 3 pól), przesuwamy kamerę za nim
void camera_show(int tx, int ty) {
    if (tx < camera_x + 3)                 camera_move(tx - (camera_x + 3), 0);
    if (tx > camera_x + VIEW_TILES_X - 4)  camera_move(tx - (camera_x + VIEW_TILES_X - 4), 0);
    if (ty < camera_y + 3)                 camera_move(0, ty - (camera_y + 3));
    if (ty > camera_y + VIEW_TILES_Y - 4)  camera_move(0, ty - (camera_y + VIEW_TILES_Y - 4));
}

// ---------------------------------------------------------------------
// RYSOWANIE
// ---------------------------------------------------------------------

// Maluje jedno pole 16x16. Wersja bez sprawdzania granic ekranu - wołamy ją
// wyłącznie dla pól, o których WIEMY, że leżą na ekranie, więc może być szybka.
static void draw_tile(int screen_x, int screen_y, const TerrainLook* look) {
    for (int row = 0; row < TILE_SIZE; row++) {
        unsigned char* pixel = backbuffer + ((screen_y + row) * SCREEN_W + screen_x) * BYTES_PER_PIXEL;
        for (int col = 0; col < TILE_SIZE; col++) {
            *pixel++ = look->b;
            *pixel++ = look->g;
            *pixel++ = look->r;
        }
    }
    if (look->sign != 0) {
        char text[2] = { look->sign, 0 };
        draw_text(screen_x + 4, screen_y, text, look->sr, look->sg, look->sb);
    }
}

void draw_world() {
    for (int row = 0; row < VIEW_TILES_Y; row++) {
        for (int col = 0; col < VIEW_TILES_X; col++) {
            Tile* tile = tile_at(camera_x + col, camera_y + row);
            draw_tile(col * TILE_SIZE, row * TILE_SIZE, &terrain_look[tile->terrain]);
        }
    }
}

void draw_symbol_on_tile(int tx, int ty, unsigned char* bitmap, int r, int g, int b) {
    if (tx < camera_x || tx >= camera_x + VIEW_TILES_X) return;
    if (ty < camera_y || ty >= camera_y + VIEW_TILES_Y) return;
    // Symbol ma 8 pikseli szerokości, pole 16 - przesuwamy o 4, żeby stał pośrodku
    draw_symbol((tx - camera_x) * TILE_SIZE + 4, (ty - camera_y) * TILE_SIZE, bitmap, r, g, b);
}

// MINIATURA: cały świat w kwadracie 128x128 pikseli w prawym dolnym rogu.
// Jeden piksel miniatury to 8x8 pól; pokazujemy teren pola ze środka tego kwadratu.
#define MINIMAP_SIZE 128
#define MINIMAP_X (SCREEN_W - MINIMAP_SIZE - 12)
#define MINIMAP_Y (VIEW_PIXELS_Y - MINIMAP_SIZE - 12)
#define MINIMAP_STEP (WORLD_TILES / MINIMAP_SIZE)       // 8 pól na piksel

void draw_minimap() {
    fill_rect(MINIMAP_X - 2, MINIMAP_Y - 2, MINIMAP_SIZE + 4, MINIMAP_SIZE + 4, 255, 255, 255);   // Ramka

    for (int my = 0; my < MINIMAP_SIZE; my++) {
        unsigned char* pixel = backbuffer + ((MINIMAP_Y + my) * SCREEN_W + MINIMAP_X) * BYTES_PER_PIXEL;
        for (int mx = 0; mx < MINIMAP_SIZE; mx++) {
            Tile* tile = tile_at(mx * MINIMAP_STEP + MINIMAP_STEP / 2, my * MINIMAP_STEP + MINIMAP_STEP / 2);
            const TerrainLook* look = &terrain_look[tile->terrain];
            *pixel++ = look->b;
            *pixel++ = look->g;
            *pixel++ = look->r;
        }
    }

    // Żółta ramka pokazuje, który fragment świata widać teraz na ekranie
    int vx = MINIMAP_X + camera_x / MINIMAP_STEP, vy = MINIMAP_Y + camera_y / MINIMAP_STEP;
    int vw = VIEW_TILES_X / MINIMAP_STEP, vh = VIEW_TILES_Y / MINIMAP_STEP + 1;
    fill_rect(vx, vy, vw, 1, 255, 255, 0);
    fill_rect(vx, vy + vh - 1, vw, 1, 255, 255, 0);
    fill_rect(vx, vy, 1, vh, 255, 255, 0);
    fill_rect(vx + vw - 1, vy, 1, vh, 255, 255, 0);
}
