// --- PLIK: include/text.h ---
// Pismo: czcionki wczytywane z plików PSF i napisy w kodowaniu UTF-8
#ifndef TEXT_H_INCLUDED
#define TEXT_H_INCLUDED

// Czcionka wbudowana w jądro (z tomu 2): 95 znaków ASCII i 18 polskich liter.
// Zostaje jako droga odwrotu - gdy plików z czcionkami nie ma albo są uszkodzone.
#define FONT_ASCII   95                          // Znaki o kodach 32..126
#define FONT_POLISH  18                          // ąćęłńóśźż ĄĆĘŁŃÓŚŹŻ
#define FONT_GLYPHS  (FONT_ASCII + FONT_POLISH)
extern const unsigned char font8x16[FONT_GLYPHS][16];
extern const unsigned short font_polish_codes[FONT_POLISH];

// Jedna pozycja spisu "kod znaku Unicode -> numer obrazka (glifu) w czcionce"
typedef struct {
    unsigned int code;
    unsigned short glyph;
} FontMapEntry;

// Czcionka w pamięci - niezależnie od tego, czy pochodzi z pliku PSF1, PSF2, czy z tablicy w jądrze
typedef struct {
    const char* name;
    int width, height;              // Rozmiar znaku w pikselach
    int row_bytes;                  // Ile bajtów zajmuje jeden wiersz znaku: (width + 7) / 8
    int glyph_bytes;                // Ile bajtów zajmuje cały znak: row_bytes * height
    int glyph_count;
    const unsigned char* glyphs;    // Obrazki znaków, jeden za drugim; w wierszu najstarszy bit = lewy piksel
    FontMapEntry* map;              // Spis kodów posortowany rosnąco - szukamy w nim połowieniem
    int map_count;
    unsigned short ascii[128];      // Skrót dla najczęstszych znaków: numer glifu albo 0xFFFF
    int missing_glyph;              // Co rysować, gdy czcionka nie zna znaku
} Font;

extern Font* font_normal;           // Czcionka całej gry (8x16)
extern Font* font_big;              // Duża czcionka do tytułów (16x32); może być ta sama co font_normal

void fonts_init();                  // Buduje czcionkę wbudowaną i próbuje wczytać czcionki z plików
int  font_load_psf(const char* path, Font* font);    // 1 = wczytano; obsługuje formaty PSF1 i PSF2

// Odczytuje jeden znak z napisu w UTF-8 i przesuwa wskaźnik za niego. Dla uszkodzonego
// ciągu bajtów zwraca 0xFFFD ("znak zastępczy") i przesuwa się o jeden bajt.
unsigned int utf8_decode(const unsigned char** text);
int utf8_encode(unsigned int code, char* out);     // Zapisuje znak jako 1-4 bajty; zwraca ich liczbę

// Rysuje napis (UTF-8) na brudnopisie; lewy górny róg w (x, y). Znak '\n' zaczyna nowy wiersz.
void draw_text(int x, int y, const char* text, int r, int g, int b);                       // Czcionką zwykłą
void draw_text_font(const Font* font, int x, int y, const char* text, int r, int g, int b);
int  text_width(const Font* font, const char* text);    // Szerokość napisu w pikselach (najdłuższego wiersza)

void fonts_report();                // Do dziennika: jakie czcionki mamy i ile znaków znają
void font_demo_toggle();            // Klawisz ' - pokazuje i chowa "próbę pisma"
void font_demo_draw();              // Rysuje próbę pisma, jeśli jest włączona

#endif
