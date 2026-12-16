// --- PLIK: include/text.h ---
#ifndef TEXT_H_INCLUDED
#define TEXT_H_INCLUDED

#define FONT_ASCII   95                          // Znaki o kodach 32..126
#define FONT_POLISH  18                          // ąćęłńóśźż ĄĆĘŁŃÓŚŹŻ
#define FONT_GLYPHS  (FONT_ASCII + FONT_POLISH)

extern const unsigned char font8x16[FONT_GLYPHS][16];
extern const unsigned short font_polish_codes[FONT_POLISH];

// Rysuje napis (zakodowany w UTF-8) na brudnopisie; lewy górny róg w (x, y)
void draw_text(int x, int y, const char* text, int r, int g, int b);

#endif
