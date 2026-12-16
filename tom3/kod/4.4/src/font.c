// --- PLIK: src/font.c ---
// Matryce znaków 8x16. Definicje (czyli same dane) mieszkają w pliku .c;
// plik font.h zawiera już tylko deklaracje "extern".

#include "font.h"


// Szablon dla litery 'S' (Osadnik)
unsigned char font_S[16] = {
    0x00, // 00000000
    0x00, // 00000000
    0x3C, // 00111100  <-- widać górny łuk 'S'!
    0x66, // 01100110
    0x60, // 01100000
    0x60, // 01100000
    0x38, // 00111000  <-- środek 'S'
    0x0C, // 00001100
    0x06, // 00000110
    0x06, // 00000110
    0x66, // 01100110
    0x3C, // 00111100  <-- dolny łuk 'S'
    0x00, // 00000000
    0x00, // 00000000
    0x00, // 00000000
    0x00  // 00000000
};

// Szablon dla Miasta (Kształt małego zamku/domku - ⌂)
unsigned char font_City[16] = {
    0x00, // 00000000
    0x00, // 00000000
    0x18, // 00011000  <-- wieża
    0x3C, // 00111100  <-- dach
    0x66, // 01100110
    0x7E, // 01111110  <-- gzyms
    0x5A, // 01011010  <-- ściany z oknami
    0x5A, // 01011010
    0x5A, // 01011010
    0x5A, // 01011010
    0x5A, // 01011010
    0x5A, // 01011010
    0x00, // 00000000
    0x00, // 00000000
    0x00, // 00000000
    0x00  // 00000000
};

// Szablon dla Kursora Myszy (Wirtualna dłoń władcy)
unsigned char font_Cursor[16] = {
    0x80, // 10000000 (Czubek strzałki)
    0xC0, // 11000000
    0xE0, // 11100000
    0xF0, // 11110000
    0xF8, // 11111000
    0xFC, // 11111100
    0xFE, // 11111110
    0xFF, // 11111111 (Najszerszy punkt)
    0xF0, // 11110000
    0xD8, // 11011000
    0x98, // 10011000
    0x0C, // 00001100 (Ogonek strzałki)
    0x0C, // 00001100
    0x06, // 00000110
    0x06, // 00000110
    0x00  // 00000000
};

// Szablon dla Wieży Sygnałowej / Sieci (Symbol 'N' jak Network / Node)
unsigned char font_Network[16] = {
    0x00, // 00000000
    0x00, // 00000000
    0xC6, // 11000110
    0xE6, // 11100110
    0xF6, // 11110110
    0xDE, // 11011110
    0xCE, // 11001110
    0xC6, // 11000110
    0xC6, // 11000110
    0xC6, // 11000110
    0xC6, // 11000110
    0x00, // 00000000
    0x00, // 00000000
    0x00, // 00000000
    0x00, // 00000000
    0x00  // 00000000
};

// Szablon dla Monety (Złoto w skarbcu Wodza)
unsigned char font_Coin[16] = {
    0x00, // 00000000
    0x00, // 00000000
    0x3C, // 00111100
    0x7E, // 01111110
    0xE7, // 11100111
    0xDB, // 11011011
    0xDF, // 11011111
    0xDF, // 11011111
    0xDB, // 11011011
    0xE7, // 11100111
    0x7E, // 01111110
    0x3C, // 00111100
    0x00, // 00000000
    0x00, // 00000000
    0x00, // 00000000
    0x00  // 00000000
};

// Szablon dla Wroga / Barbarzyńcy (Litera 'E' - Enemy)
unsigned char font_Enemy[16] = {
    0x00, // 00000000
    0x00, // 00000000
    0x7E, // 01111110
    0x60, // 01100000
    0x60, // 01100000
    0x60, // 01100000
    0x7C, // 01111100
    0x60, // 01100000
    0x60, // 01100000
    0x60, // 01100000
    0x7E, // 01111110
    0x00, // 00000000
    0x00, // 00000000
    0x00, // 00000000
    0x00, // 00000000
    0x00  // 00000000
};

// Wieża sygnałowa: kamienna podstawa...
unsigned char font_Tower[16] = {
    0x00, // 00000000
    0x00, // 00000000
    0x00, // 00000000
    0x00, // 00000000
    0x00, // 00000000
    0x00, // 00000000
    0x5A, // 01011010
    0x7E, // 01111110
    0x3C, // 00111100
    0x3C, // 00111100
    0x3C, // 00111100
    0x3C, // 00111100
    0x3C, // 00111100
    0x7E, // 01111110
    0x7E, // 01111110
    0x00  // 00000000
};

// ...i ogień na jej szczycie (rysowany tylko wtedy, gdy wieża świeci)
unsigned char font_Flame[16] = {
    0x10, // 00010000
    0x18, // 00011000
    0x3C, // 00111100
    0x7E, // 01111110
    0x7E, // 01111110
    0x3C, // 00111100
    0x00, // 00000000
    0x00, // 00000000
    0x00, // 00000000
    0x00, // 00000000
    0x00, // 00000000
    0x00, // 00000000
    0x00, // 00000000
    0x00, // 00000000
    0x00, // 00000000
    0x00  // 00000000
};
