// --- PLIK: font.h ---
// Nasza prywatna kuźnia czcionek.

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
