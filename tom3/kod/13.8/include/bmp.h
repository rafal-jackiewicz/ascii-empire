// --- PLIK: include/bmp.h ---
// Obrazy: wczytywanie plików BMP i rysowanie ich fragmentów na brudnopisie
#ifndef BMP_H_INCLUDED
#define BMP_H_INCLUDED

#include "screen.h"

// NAGŁÓWEK PLIKU (14 bajtów). Wszystkie liczby w pliku BMP są zapisane od najmłodszego bajtu.
typedef struct {
    unsigned char  signature[2];    // Zawsze litery 'B' i 'M'
    unsigned int   file_size;       // Rozmiar całego pliku
    unsigned int   reserved;
    unsigned int   data_offset;     // W którym bajcie pliku zaczynają się piksele
} __attribute__((packed)) BmpFileHeader;

// NAGŁÓWEK OBRAZU (40 bajtów w najczęstszej odmianie; nowsze odmiany są dłuższe i zgodne w tych polach)
typedef struct {
    unsigned int   header_size;     // Rozmiar TEGO nagłówka: 40 albo więcej
    int            width;           // Szerokość w pikselach
    int            height;          // Wysokość; DODATNIA = linie zapisane od dołu do góry, ujemna = od góry
    unsigned short planes;          // Zawsze 1
    unsigned short bits_per_pixel;  // U nas: 24 albo 32
    unsigned int   compression;     // 0 = bez kompresji, 3 = "maski bitowe" (zwykły układ 32-bitowy)
    unsigned int   image_size;
    int            x_resolution, y_resolution;
    unsigned int   colors_used, colors_important;
} __attribute__((packed)) BmpInfoHeader;

// Obraz w pamięci: piksele w formacie brudnopisu, linie od góry do dołu.
// Najstarszy bajt piksela mówi, czy piksel jest widoczny: 0xFF = tak, 0 = przezroczysty.
typedef struct {
    int width, height;
    Pixel* pixels;                  // width * height pikseli; 0 = obraz niewczytany
} Image;

#define PIXEL_OPAQUE 0xFF000000u

// Wczytuje plik BMP (24 albo 32 bity na piksel, bez kompresji). Kolor (255, 0, 255) w pliku 24-bitowym
// oznacza "przezroczyste". Zwraca 1, gdy się udało; przy błędzie wypisuje powód do dziennika i zwraca 0.
int  image_load_bmp(const char* path, Image* image);
void image_free(Image* image);

// Rysuje prostokątny wycinek obrazu (sx, sy, w, h) na brudnopisie w punkcie (dx, dy).
// Piksele przezroczyste pomija; to, co wystaje poza ekran, przycina.
void draw_image_part(const Image* image, int sx, int sy, int w, int h, int dx, int dy);

// To samo, ale czyste szarości (R = G = B) zabarwia podanym kolorem - tak nadajemy barwę właściciela
void draw_image_part_tinted(const Image* image, int sx, int sy, int w, int h, int dx, int dy, int r, int g, int b);

#endif
