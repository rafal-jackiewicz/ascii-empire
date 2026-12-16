// --- PLIK: include/map.h ---
// Wielka Mapa: świat zbudowany z kafelków
#ifndef MAP_H_INCLUDED
#define MAP_H_INCLUDED

#include "types.h"

#define TILE_SIZE      16                // Kafelek (pole) ma na ekranie 16x16 pikseli
#define REGION_TILES   32                // Region to kwadrat 32x32 pola (równo jedna strona pamięci)...
// ŚWIAT WIĘKSZY NIŻ 4 GB (rozdział 10.4)
// W jądrze 32-bitowym świat miał 32 x 32 regiony i zajmował 4 MB adresów - na więcej nie było miejsca,
// bo cała górna połowa przestrzeni adresowej liczyła 1 GB. Teraz bok świata ma 2048 regionów:
// 65 536 pól, razem ponad 4 miliardy pól i 16 GB ADRESÓW. Takiej tablicy nie da się nawet
// zadeklarować w programie 32-bitowym. Pamięci nadal zużywamy tyle, ile gracz odkrył.
#define WORLD_REGIONS  2048              // ...a świat to kwadrat 2048x2048 regionów
#define WORLD_TILES    (REGION_TILES * WORLD_REGIONS)        // 65 536 pól wzdłuż każdego boku
#define WORLD_REGION_COUNT (WORLD_REGIONS * WORLD_REGIONS)   // 4 194 304 regiony
#define WORLD_BYTES    ((uptr)WORLD_REGION_COUNT * 4096)     // 16 GB adresów; liczone w 64 bitach, bo w 32 się nie mieści
// "Ziemia Ojczysta": lewy górny róg świata o boku 32 regionów - dawny cały świat. Pokazuje ją miniatura.
#define HOME_REGIONS   32
#define HOME_TILES     (REGION_TILES * HOME_REGIONS)

#define STATUS_BAR_PIXELS 32             // Dolne 32 piksele ekranu to pasek stanu

// Ile pól mieści się na ekranie - zależy od rozmiaru ekranu, więc to już nie stałe, tylko
// zmienne wyliczane raz, w world_init(). Dla 1024x768: 64 pola w poziomie i 46 w pionie.
extern int view_tiles_x, view_tiles_y;
extern int view_pixels_y;                // Wysokość mapy w pikselach (= gdzie zaczyna się pasek stanu)

// Rodzaje terenu
#define T_OCEAN     0
#define T_SAND      1
#define T_GRASS     2
#define T_FOREST    3
#define T_HILLS     4
#define T_MOUNTAIN  5

// Kolor łąki (testy automatyczne rozpoznają po nim ląd)
#define LAND_R 40
#define LAND_G 140
#define LAND_B 60

// Jedno pole mapy: dokładnie 4 bajty.
// Region 32x32 pola zajmuje więc 32 * 32 * 4 = 4096 bajtów - równo jedną ramkę pamięci!
typedef struct {
    unsigned char terrain;      // Rodzaj terenu (T_OCEAN, T_GRASS...)
    unsigned char owner;        // Do kogo należy pole (0 = do nikogo)
    unsigned char building;     // Co na nim stoi (0 = nic)
    unsigned char reserved;     // Miejsce na przyszłe pomysły
} Tile;

void map_set_season(int season);  // Wybiera paletę kolorów terenu (0 = wiosna ... 3 = zima)
extern unsigned int world_seed; // Ziarno generatora terenu (0 = świat domyślny)
extern int camera_x, camera_y;  // Które pole świata widać w lewym górnym rogu ekranu
void camera_jump(int tx, int ty);       // Rozkaz "wyprawa": ustawia kamerę tak, by pole (tx, ty) było na środku ekranu

void world_init();                          // Rezerwuje adresy dla świata (bez przydzielania pamięci!)
// Woła ją procedura błędu strony tuż po przydzieleniu ramki nowemu regionowi
void world_region_discovered(unsigned int region, uptr touched_address, uptr frame);
int world_region_known(unsigned int region);        // Czy region ma już swoją ramkę?
unsigned int world_discovered_count();              // Ile regionów odkryto do tej pory
Tile* tile_at(int tx, int ty);              // Wskaźnik na pole o współrzędnych (tx, ty)
int is_walkable(int tx, int ty);            // Czy po tym polu da się chodzić?

void camera_move(int dx, int dy);           // Przesuwa kamerę o (dx, dy) pól
void camera_follow_mouse();                 // Kursor przy krawędzi ekranu przewija mapę
void camera_show(int tx, int ty);           // Dba, by pole (tx, ty) było widoczne

void draw_world();                          // Rysuje widoczny fragment mapy
void map_tile_changed(int tx, int ty);      // "To pole wygląda teraz inaczej" - wolno wołać z dowolnego wątku
unsigned int map_tiles_per_frame();         // Średnio ile pól mapy odmalowujemy na klatkę (do raportu)
void draw_minimap();                        // Rysuje miniaturę całego świata
// Rysuje obiekt na polu świata: sprite z atlasu (patrz tiles.h) albo, zastępczo, symbol 8x16
void draw_object_on_tile(int tx, int ty, int sprite, int tinted, unsigned char* bitmap, int r, int g, int b);

#endif
