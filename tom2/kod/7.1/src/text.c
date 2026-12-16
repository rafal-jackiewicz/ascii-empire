// --- PLIK: src/text.c ---
// Pisanie tekstu po ekranie: pełny alfabet 8x16 zamiast kilku ręcznie rysowanych symboli

#include "screen.h"
#include "text.h"

// Zamienia kod znaku (Unicode) na numer glifu w tablicy font8x16.
// Nieznane znaki rysujemy jako znak zapytania.
static int glyph_index(unsigned int code) {
    if (code >= 32 && code <= 126) return (int)code - 32;
    for (int i = 0; i < FONT_POLISH; i++) {
        if (font_polish_codes[i] == code) return FONT_ASCII + i;
    }
    return '?' - 32;
}

void draw_text(int x, int y, const char* text, int r, int g, int b) {
    const unsigned char* p = (const unsigned char*)text;
    int start_x = x;

    while (*p != 0) {
        unsigned int code = *p++;

        if (code == '\n') {          // Nowa linia: wracamy do lewej krawędzi, wiersz niżej
            x = start_x;
            y += 16;
            continue;
        }

        // UTF-8: polskie litery zajmują DWA bajty. Pierwszy ma postać 110xxxxx,
        // drugi 10xxxxxx; z "iksów" sklejamy 11-bitowy kod znaku.
        if ((code & 0xE0) == 0xC0 && (*p & 0xC0) == 0x80) {
            code = ((code & 0x1F) << 6) | (*p & 0x3F);
            p++;
        }

        // draw_symbol oczekuje wskaźnika na 16 bajtów matrycy - dokładnie tyle ma glif
        draw_symbol(x, y, (unsigned char*)font8x16[glyph_index(code)], r, g, b);
        x += 8;
    }
}
