// --- PLIK: src/map.c ---
// Wielka Mapa: świat 1024x1024 pola, kamera i miniatura

#include "io.h"
#include "screen.h"
#include "text.h"
#include "font.h"
#include "kprintf.h"
#include "pmm.h"
#include "vmm.h"
#include "mouse.h"
#include "timer.h"
#include "map.h"
#include "rtc.h"
#include "tiles.h"
#include "sync.h"
#include "panel.h"
#include "process.h"

int camera_x = 0, camera_y = 0;

// Cały świat: 2048 x 2048 regionów, razem 16 GB ADRESÓW zaczynających się od WORLD_BASE.
// Pamięci pod tymi adresami na początku nie ma wcale - region dostaje swoją ramkę
// dopiero wtedy, gdy ktoś po raz pierwszy do niego zajrzy.
static Tile* world = (Tile*)WORLD_BASE;
static unsigned int discovered_regions = 0;

// Środek "Ziemi Ojczystej": okolica, w której zawsze jest ląd (tu stoi Stolica)
#define HOME_X 520
#define HOME_Y 500

// Wygląd terenu: kolor tła, znak ASCII i kolor znaku
typedef struct {
    unsigned char r, g, b;      // Kolor pola
    char sign;                  // Znak rysowany na polu (0 = brak)
    unsigned char sr, sg, sb;   // Kolor znaku
} TerrainLook;

// Wygląd terenu w czterech porach roku. Ocean, piasek i góry prawie się nie zmieniają;
// łąki i lasy - bardzo. Pora roku pochodzi z kalendarza gry (plik rtc.c).
static const TerrainLook season_look[4][6] = {
    {   // Wiosna: świeża zieleń
        {   0,  50, 200,  0,     0,   0,   0 },   // T_OCEAN
        { 214, 196, 130,  0,     0,   0,   0 },   // T_SAND
        {  70, 170,  70,  0,     0,   0,   0 },   // T_GRASS
        {  40, 130,  50, '^',  120, 210, 110 },   // T_FOREST
        { 120, 140,  70, 'n',  190, 210, 120 },   // T_HILLS
        { 120, 120, 120, 'A',  235, 235, 235 },   // T_MOUNTAIN
    },
    {   // Lato: kolory znane z tomu 2
        {   0,  50, 200,  0,     0,   0,   0 },
        { 214, 196, 130,  0,     0,   0,   0 },
        { LAND_R, LAND_G, LAND_B, 0, 0, 0, 0 },
        {  24, 100,  44, '^',   90, 180,  90 },
        { 120, 130,  70, 'n',  190, 200, 120 },
        { 120, 120, 120, 'A',  235, 235, 235 },
    },
    {   // Jesień: złoto i rdza
        {   0,  45, 170,  0,     0,   0,   0 },
        { 205, 185, 125,  0,     0,   0,   0 },
        { 160, 140,  60,  0,     0,   0,   0 },
        { 150,  80,  30, '^',  220, 150,  60 },
        { 130, 115,  65, 'n',  190, 170, 110 },
        { 115, 115, 115, 'A',  225, 225, 225 },
    },
    {   // Zima: śnieg
        {  20,  60, 150,  0,     0,   0,   0 },
        { 210, 205, 190,  0,     0,   0,   0 },
        { 225, 230, 235,  0,     0,   0,   0 },
        { 150, 170, 160, '^',   60, 110,  80 },
        { 200, 205, 210, 'n',  140, 150, 160 },
        { 140, 140, 150, 'A',  255, 255, 255 },
    },
};

// Tablica wyglądu na bieżącą klatkę; przełączamy ją raz na klatkę, nie przy każdym polu
static const TerrainLook* terrain_look = season_look[SEASON_SUMMER];
static int current_season = SEASON_SUMMER;       // Numer pory roku = numer wiersza w atlasie kafelków

void map_set_season(int season) {
    current_season = season & 3;
    terrain_look = season_look[current_season];
}

// ---------------------------------------------------------------------
// ADRESOWANIE PÓL
// Pola jednego regionu leżą w pamięci obok siebie (to ważne: region = ramka).
// Adres pola = początek świata + numer regionu * 1024 pola + numer pola w regionie.
// ---------------------------------------------------------------------
Tile* tile_at(int tx, int ty) {
    // Numer regionu sięga 4 milionów, a pól w regionie jest 1024: iloczyn nie mieści się w typie int.
    // Liczymy więc w typie uptr - to jedna z tych linii, które po przejściu na 64 bity "same" się nie poprawiły.
    uptr region = (uptr)(ty / REGION_TILES) * WORLD_REGIONS + (uptr)(tx / REGION_TILES);
    uptr inside = (uptr)(ty % REGION_TILES) * REGION_TILES + (uptr)(tx % REGION_TILES);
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

// Ziarno świata: dodawane do ziaren wszystkich warstw szumu. Inna liczba = zupełnie inna mapa.
// Ustawia je scenariusz (plik SCENARIO.TXT), zanim ktokolwiek zajrzy do pierwszego regionu.
unsigned int world_seed = 0;

static unsigned char generate_terrain(int tx, int ty) {
    // Trzy warstwy szumu: kontynenty (oczko 64), zatoki (16) i poszarpane brzegi (4)
    int height = (4 * smooth_noise(tx, ty, 64, world_seed + 1) + 2 * smooth_noise(tx, ty, 16, world_seed + 2)
                  + smooth_noise(tx, ty, 4, world_seed + 3)) / 7;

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
    if (height < 180) return smooth_noise(tx, ty, 8, world_seed + 4) > 150 ? T_FOREST : T_GRASS;
    if (height < 196) return T_HILLS;
    return T_MOUNTAIN;
}

int view_tiles_x = 64, view_tiles_y = 46, view_pixels_y = 736;

void world_init() {
    // Rozmiar widoku wynika z rozmiaru ekranu: tyle pełnych pól, ile się zmieści nad paskiem stanu
    view_tiles_x = (screen_width - PANEL_WIDTH) / TILE_SIZE;       // Prawą krawędź ekranu zajmuje panel boczny
    view_tiles_y = (screen_height - STATUS_BAR_PIXELS) / TILE_SIZE;
    view_pixels_y = view_tiles_y * TILE_SIZE;
    // Koniec z przydzielaniem 4 MB i generowaniem miliona pól na starcie.
    // Wystarczy... nic nie robić: adresy są nasze, a ramki pojawią się same.
    kprintf("Mapa: %dx%d pól zajmuje adresy %p-%p; przydzielonych ramek: 0\n",
            WORLD_TILES, WORLD_TILES, (void*)WORLD_BASE, (void*)(WORLD_BASE + WORLD_BYTES - 1));

    // Kamera startuje tak, by Stolica była na środku ekranu
    camera_x = HOME_X - view_tiles_x / 2;
    camera_y = HOME_Y - view_tiles_y / 2;
}

// Region właśnie dostał ramkę (świeżą, z przypadkową zawartością) - generujemy jego teren.
// Region to 32x32 pola leżące w pamięci jedno za drugim, czyli dokładnie jedna strona.
void world_region_discovered(unsigned int region, uptr touched_address, uptr frame) {
    int first_tx = (region % WORLD_REGIONS) * REGION_TILES;
    int first_ty = (region / WORLD_REGIONS) * REGION_TILES;
#ifdef FOG_PUBLISH_FIRST
    Tile* tiles = tile_at(first_tx, first_ty);          // Piszemy przez adres mapy (strona już podpięta)
#else
    Tile* tiles = (Tile*)P2V(frame);                    // Piszemy wprost do ramki: mapa jej jeszcze nie widzi
#endif

    for (int y = 0; y < REGION_TILES; y++) {
        for (int x = 0; x < REGION_TILES; x++) {
            Tile* tile = &tiles[y * REGION_TILES + x];
            tile->terrain = generate_terrain(first_tx + x, first_ty + y);
            tile->owner = 0;
            tile->building = 0;
            tile->reserved = 0;
        }
    }
    __sync_fetch_and_add(&discovered_regions, 1);
    kprintf("[%u] Mgła Wojny: błąd strony pod adresem %p -> region (%u, %u) odkryty, ramka %p, razem %u\n",
            global_ticks, (void*)touched_address, region % WORLD_REGIONS, region / WORLD_REGIONS, (void*)frame, discovered_regions);
}

// O tym, czy region jest odkryty, nie musimy prowadzić żadnych osobnych notatek:
// wystarczy zapytać tablice stron, czy jego strona ma już ramkę.
int world_region_known(unsigned int region) {
    uptr physical;
    return vmm_translate(WORLD_BASE + (uptr)region * PAGE_SIZE, &physical);
}

unsigned int world_discovered_count() { return discovered_regions; }

// ---------------------------------------------------------------------
// KAMERA
// ---------------------------------------------------------------------
void camera_move(int dx, int dy) {
    camera_x += dx;
    camera_y += dy;
    if (camera_x < 0) camera_x = 0;
    if (camera_y < 0) camera_y = 0;
    if (camera_x > WORLD_TILES - view_tiles_x) camera_x = WORLD_TILES - view_tiles_x;
    if (camera_y > WORLD_TILES - view_tiles_y) camera_y = WORLD_TILES - view_tiles_y;
}

// WYPRAWA: skok kamery w dowolne miejsce świata. Samo narysowanie ekranu odkryje tamtejsze regiony.
void camera_jump(int tx, int ty) {
    camera_x = tx - view_tiles_x / 2;
    camera_y = ty - view_tiles_y / 2;
    camera_move(0, 0);              // Pilnuje krawędzi świata
}

// Kursor myszy dosunięty do krawędzi ekranu przewija mapę (2 pola na każde tyknięcie zegara)
void camera_follow_mouse() {
    static unsigned int last_scroll_tick = 0;
    if (global_ticks == last_scroll_tick) return;
    last_scroll_tick = global_ticks;

    if (mouse_x <= 4)             camera_move(-2, 0);
    if (mouse_x >= screen_width - 12) camera_move(2, 0);       // Prawa krawędź EKRANU (kursor nad panelem), nie mapy
    if (mouse_y <= 4)             camera_move(0, -2);
    if (mouse_y >= screen_height - 20) camera_move(0, 2);
}

// Jeśli pole wyszło poza ekran (z marginesem 3 pól), przesuwamy kamerę za nim
void camera_show(int tx, int ty) {
    if (tx < camera_x + 3)                 camera_move(tx - (camera_x + 3), 0);
    if (tx > camera_x + view_tiles_x - 4)  camera_move(tx - (camera_x + view_tiles_x - 4), 0);
    if (ty < camera_y + 3)                 camera_move(0, ty - (camera_y + 3));
    if (ty > camera_y + view_tiles_y - 4)  camera_move(0, ty - (camera_y + view_tiles_y - 4));
}

// ---------------------------------------------------------------------
// RYSOWANIE
// ---------------------------------------------------------------------

// Maluje jedno pole 16x16. Wersja bez sprawdzania granic ekranu - wołamy ją
// wyłącznie dla pól, o których WIEMY, że leżą na ekranie, więc może być szybka.
static void draw_tile(int screen_x, int screen_y, const TerrainLook* look) {
    Pixel color = RGB(look->r, look->g, look->b);
    for (int row = 0; row < TILE_SIZE; row++) {
        Pixel* pixel = backbuffer + (screen_y + row) * screen_width + screen_x;
        for (int col = 0; col < TILE_SIZE; col++) *pixel++ = color;
    }
    if (look->sign != 0) {
        char text[2] = { look->sign, 0 };
        draw_text(screen_x + 4, screen_y, text, look->sr, look->sg, look->sb);
    }
}

// ZMIANY NA MAPIE ZGŁASZANE Z INNYCH WĄTKÓW
// Osadę zakłada program użytkownika - w wywołaniu systemowym, być może na innym procesorze.
// Nie wolno mu grzebać w śladzie zmian ekranu (należy do pętli gry), więc tylko dopisuje pole
// do krótkiej listy pod blokadą. Pętla gry odbiera listę na początku rysowania mapy.
#define CHANGED_MAX 64
static Spinlock changed_lock = SPINLOCK_INIT;
static struct { int tx, ty; } changed_tiles[CHANGED_MAX];
static int changed_count = 0, changed_overflow = 0;

void map_tile_changed(int tx, int ty) {
    spin_lock(&changed_lock);
    if (changed_count < CHANGED_MAX) { changed_tiles[changed_count].tx = tx; changed_tiles[changed_count].ty = ty; changed_count++; }
    else changed_overflow = 1;              // Lista pełna: prościej odmalować wszystko, niż zgubić zmianę
    spin_unlock(&changed_lock);
}

// Do raportu: średnia liczba odmalowanych pól z ostatnich 100 klatek
static unsigned int tiles_drawn_sum = 0, world_frames = 0, tiles_average = 0;
unsigned int map_tiles_per_frame() { return tiles_average; }

void draw_world() {
    int with_tiles = tiles_active();        // Pytamy raz na klatkę, nie przy każdym polu

    // Kiedy trzeba odmalować CAŁĄ mapę? Gdy zmieniło się coś, od czego zależy każde pole:
    // położenie kamery, pora roku, rodzaj grafiki - albo gdy ekran prosi o pełną klatkę.
    static int last_camera_x = -1, last_camera_y = -1, last_season = -1, last_tiles = -1;
    int everything = screen_full_frame() || screen_mode != SCREEN_MODE_DAMAGE ||
                     camera_x != last_camera_x || camera_y != last_camera_y || current_season != last_season || with_tiles != last_tiles;
    last_camera_x = camera_x; last_camera_y = camera_y; last_season = current_season; last_tiles = with_tiles;

    // Pola zgłoszone przez inne wątki. Sprawdzamy je PRZED rysowaniem i zaznaczamy na liście lokalnej.
    static unsigned char forced[CHANGED_MAX][2];
    int forced_count = 0;
    spin_lock(&changed_lock);
    if (changed_overflow) everything = 1;
    for (int i = 0; i < changed_count; i++) {
        int col = changed_tiles[i].tx - camera_x, row = changed_tiles[i].ty - camera_y;
        if (col >= 0 && col < view_tiles_x && row >= 0 && row < view_tiles_y) { forced[forced_count][0] = (unsigned char)col; forced[forced_count][1] = (unsigned char)row; forced_count++; }
    }
    changed_count = 0;
    changed_overflow = 0;
    spin_unlock(&changed_lock);

    // Mapa rysuje bez zostawiania śladu: jej pola to "tło". Ale skoro odmalowujemy wszystko albo pole
    // zgłoszone z zewnątrz, to obraz na ekranie się zmienia - i trzeba go będzie wysłać.
    if (everything) screen_damage(0, 0, view_tiles_x * TILE_SIZE, view_pixels_y);
    for (int i = 0; i < forced_count; i++) screen_damage(forced[i][0] * TILE_SIZE, forced[i][1] * TILE_SIZE, TILE_SIZE, TILE_SIZE);
    screen_damage_pause(1);

    for (int row = 0; row < view_tiles_y; row++) {
        for (int col = 0; col < view_tiles_x; col++) {
            if (!everything && !screen_cell_dirty(col, row)) {
                // Po tym polu nic nie narysowano w poprzedniej klatce - wygląda dobrze, zostawiamy.
                // (Chyba że jest na liście zgłoszonych; lista jest krótka, więc szukamy po prostu.)
                int listed = 0;
                for (int i = 0; i < forced_count && !listed; i++) listed = (forced[i][0] == col && forced[i][1] == row);
                if (!listed) continue;
            }
            tiles_drawn_sum++;
            Tile* tile = tile_at(camera_x + col, camera_y + row);
            if (with_tiles) tiles_draw_terrain(col * TILE_SIZE, row * TILE_SIZE, tile->terrain, current_season, camera_x + col, camera_y + row);
            else            draw_tile(col * TILE_SIZE, row * TILE_SIZE, &terrain_look[tile->terrain]);

            // Osada założona przez program użytkownika: namiot (albo domek) w kolorze właściciela
            if (tile->building != 0) {
                int r, g, b;
                civilization_color(tile->owner, &r, &g, &b);
                if (with_tiles) tiles_draw_sprite(SPRITE_SETTLEMENT, col * TILE_SIZE, row * TILE_SIZE, 1, r, g, b);
                else            draw_symbol(col * TILE_SIZE + 4, row * TILE_SIZE, font_City, r, g, b);
            }
        }
    }
    screen_damage_pause(0);
    if (++world_frames == 100) { tiles_average = tiles_drawn_sum / 100; tiles_drawn_sum = 0; world_frames = 0; }
}

// OBIEKT NA POLU ŚWIATA: sprite z atlasu albo - gdy atlasu nie ma lub jest wyłączony - dawny symbol 8x16.
// Każde miejsce w grze podaje OBA wyglądy; który zostanie użyty, rozstrzyga się tutaj.
// 'tinted' = 1 oznacza sprite zabarwiany kolorem (r, g, b); symbol-litera dostaje ten kolor zawsze.
void draw_object_on_tile(int tx, int ty, int sprite, int tinted, unsigned char* bitmap, int r, int g, int b) {
    if (tx < camera_x || tx >= camera_x + view_tiles_x) return;
    if (ty < camera_y || ty >= camera_y + view_tiles_y) return;
    int x = (tx - camera_x) * TILE_SIZE, y = (ty - camera_y) * TILE_SIZE;
    if (tiles_active()) tiles_draw_sprite(sprite, x, y, tinted, r, g, b);
    else                draw_symbol(x + 4, y, bitmap, r, g, b);     // Symbol ma 8 pikseli szerokości, pole 16 - stąd +4
}

// MINIATURA: Ziemia Ojczysta (lewy górny róg świata, 1024x1024 pola) w kwadracie 128x128 pikseli.
// Całego świata nie pokażemy: jeden piksel musiałby oznaczać 512x512 pól.
// Jeden piksel miniatury to 8x8 pól; pokazujemy teren pola ze środka tego kwadratu.
#define MINIMAP_SIZE 128
#define MINIMAP_X (screen_width - PANEL_WIDTH + (PANEL_WIDTH - MINIMAP_SIZE) / 2)     // Pośrodku panelu bocznego
#define MINIMAP_Y (view_pixels_y - MINIMAP_SIZE - 12)
#define MINIMAP_STEP (HOME_TILES / MINIMAP_SIZE)        // 8 pól na piksel

void draw_minimap() {
    fill_rect(MINIMAP_X - 2, MINIMAP_Y - 2, MINIMAP_SIZE + 4, MINIMAP_SIZE + 4, 255, 255, 255);   // Ramka

    // UWAGA: miniatura NIE MOŻE zaglądać do nieodkrytych regionów - samo zajrzenie
    // by je odkryło! Najpierw pytamy więc tablice stron, które regiony już istnieją.
    static unsigned char known[HOME_REGIONS * HOME_REGIONS];
    for (unsigned int ry = 0; ry < HOME_REGIONS; ry++) {
        for (unsigned int rx = 0; rx < HOME_REGIONS; rx++) {
            known[ry * HOME_REGIONS + rx] = world_region_known(ry * WORLD_REGIONS + rx);
        }
    }

    for (int my = 0; my < MINIMAP_SIZE; my++) {
        Pixel* pixel = backbuffer + (MINIMAP_Y + my) * screen_width + MINIMAP_X;
        for (int mx = 0; mx < MINIMAP_SIZE; mx++) {
            int tx = mx * MINIMAP_STEP + MINIMAP_STEP / 2, ty = my * MINIMAP_STEP + MINIMAP_STEP / 2;
            if (!known[(ty / REGION_TILES) * HOME_REGIONS + tx / REGION_TILES]) {
                *pixel++ = RGB(40, 40, 40);                         // Mgła Wojny: ciemna szarość
                continue;
            }
            const TerrainLook* look = &terrain_look[tile_at(tx, ty)->terrain];
            *pixel++ = RGB(look->r, look->g, look->b);
        }
    }

    // Żółta ramka pokazuje, który fragment świata widać teraz na ekranie (o ile kamera jest w Ziemi Ojczystej)
    if (camera_x + view_tiles_x > HOME_TILES || camera_y + view_tiles_y > HOME_TILES) return;
    int vx = MINIMAP_X + camera_x / MINIMAP_STEP, vy = MINIMAP_Y + camera_y / MINIMAP_STEP;
    int vw = view_tiles_x / MINIMAP_STEP, vh = view_tiles_y / MINIMAP_STEP + 1;
    fill_rect(vx, vy, vw, 1, 255, 255, 0);
    fill_rect(vx, vy + vh - 1, vw, 1, 255, 255, 0);
    fill_rect(vx, vy, 1, vh, 255, 255, 0);
    fill_rect(vx + vw - 1, vy, 1, vh, 255, 255, 0);
}
