// --- PLIK: include/screen.h ---
// Płótno: ekran o rozmiarze i formacie pikseli odczytanych z informacji o trybie graficznym
#ifndef SCREEN_H_INCLUDED
#define SCREEN_H_INCLUDED

#include "boot.h"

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
    unsigned int framebuffer_bytes; // Rozmiar pamięci obrazu karty: pitch * full_height
    // OKNO W EKRANIE (rozdział 12.5). Gdy karta pracuje w trybie większym niż 1920x1200, gra zajmuje
    // środkowy prostokąt o tym rozmiarze: width i height opisują PROSTOKĄT GRY, a nie cały ekran.
    int full_width, full_height;    // Rozmiar całego ekranu karty
    unsigned int origin_bytes;      // O ile bajtów od początku pamięci karty leży lewy górny róg prostokąta gry
} ScreenMode;

extern ScreenMode screen;
extern int screen_width, screen_height;     // Skróty do screen.width i screen.height

extern volatile unsigned char *vram;   // Prawdziwa pamięć wideo (LFB)
extern Pixel *backbuffer;              // Ukryty brudnopis w RAM: screen_width * screen_height pikseli

// Sprawdza tryb podany przez program rozruchowy i zapamiętuje jego parametry. 0 = trybu nie obsłużymy.
int screen_init(const BootInfo* info);
void screen_report();                  // Wypisuje parametry trybu do dziennika

void memory_copy(unsigned char* source, unsigned char* dest, int n_bytes);
// Okno przycinania: prostokąt, poza który funkcje rysujące nie wychodzą (domyślnie cały ekran)
extern int clip_x0, clip_y0, clip_x1, clip_y1;
void screen_set_clip(int x, int y, int w, int h);
void screen_reset_clip();

void put_pixel(int x, int y, Pixel color);
void draw_symbol(int pos_x, int pos_y, unsigned char* bitmap, int r, int g, int b);
void fill_rect(int x, int y, int w, int h, int r, int g, int b);
void clear_backbuffer();
void swap_buffers();                   // Przenosi brudnopis na ekran wybranym sposobem
void swap_buffers_full();              // Zawsze cały obraz - ekran awarii
extern Pixel *shown;                   // Kopia tego, co jest teraz na ekranie (przydziela main.c; potrzebna sposobowi 1)

// Sposób wysyłania obrazu na kartę
#define SCREEN_MODE_FULL    0          // Zawsze cały obraz
#define SCREEN_MODE_COMPARE 1          // Porównanie z poprzednią klatką, kwadrat po kwadracie
#define SCREEN_MODE_DAMAGE  2          // Ślad zmian: wysyłamy kratki, po których coś narysowano
extern int screen_mode;
void screen_toggle_mode();             // Klawisz . - następny sposób

// Ślad zmian (kratki 16x16 pikseli)
void screen_damage(int x, int y, int w, int h);    // "Po tym prostokącie coś narysowałem"
void screen_damage_pause(int paused);  // 1 = rysowanie przestaje zostawiać ślad (używa tego mapa), 0 = znów zostawia
void screen_invalidate();              // Następną klatkę trzeba narysować i wysłać w całości
int  screen_full_frame();              // Czy bieżąca klatka jest rysowana w całości?
int  screen_cell_dirty(int cx, int cy);    // Czy w poprzedniej klatce coś narysowano po kratce (cx, cy)?

// Pomiar czasu klatki (klawisz /)
void screen_frame_begin();             // Wołać przed rysowaniem klatki
void screen_present();                 // swap_buffers() z pomiarem; wołać zamiast niego w pętli gry
void screen_stats_report();

#endif
