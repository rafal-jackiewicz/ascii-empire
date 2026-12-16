// --- PLIK: include/screen.h ---
// Płótno: ekran o rozmiarze i formacie pikseli odczytanych z informacji o trybie graficznym
#ifndef SCREEN_H_INCLUDED
#define SCREEN_H_INCLUDED

#include "multiboot.h"

// Kolor piksela w BRUDNOPISIE: zawsze 32 bity w układzie 0x00RRGGBB, niezależnie od tego,
// jak piksele układa karta graficzna. Zamianą na format karty zajmuje się wyłącznie swap_buffers().
typedef unsigned int Pixel;
#define RGB(r, g, b) ((((unsigned int)(r) & 0xFF) << 16) | (((unsigned int)(g) & 0xFF) << 8) | ((unsigned int)(b) & 0xFF))

// Wszystko, co wiemy o trybie graficznym. Wypełnia screen_init() na podstawie danych od GRUB-a.
typedef struct {
    int width, height;              // Rozmiar ekranu w pikselach
    int pitch;                      // Ile BAJTÓW zajmuje jedna linia w pamięci karty (bywa więcej niż szerokość * piksel)
    int bits_per_pixel;             // 15, 16, 24 albo 32
    int bytes_per_pixel;
    int red_position, red_size;     // Od którego bitu zaczyna się składowa czerwona i ile ma bitów
    int green_position, green_size;
    int blue_position, blue_size;
    int fast;                       // 1 = format karty jest taki sam jak brudnopisu (kopiujemy całe linie)
    unsigned int framebuffer_bytes; // Rozmiar pamięci obrazu karty: pitch * height
} ScreenMode;

extern ScreenMode screen;
extern int screen_width, screen_height;     // Skróty do screen.width i screen.height

extern volatile unsigned char *vram;   // Prawdziwa pamięć wideo (LFB)
extern Pixel *backbuffer;              // Ukryty brudnopis w RAM: screen_width * screen_height pikseli

// Sprawdza tryb podany przez program rozruchowy i zapamiętuje jego parametry. 0 = trybu nie obsłużymy.
int screen_init(const MultibootInfo* mbi);
void screen_report();                  // Wypisuje parametry trybu do dziennika

void memory_copy(unsigned char* source, unsigned char* dest, int n_bytes);
void put_pixel(int x, int y, Pixel color);
void draw_symbol(int pos_x, int pos_y, unsigned char* bitmap, int r, int g, int b);
void fill_rect(int x, int y, int w, int h, int r, int g, int b);
void clear_backbuffer();
void swap_buffers();

// Pomiar czasu klatki (klawisz /)
void screen_frame_begin();             // Wołać przed rysowaniem klatki
void screen_present();                 // swap_buffers() z pomiarem; wołać zamiast niego w pętli gry
void screen_stats_report();

#endif
