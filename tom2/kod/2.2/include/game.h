// --- PLIK: include/game.h ---
#ifndef GAME_H_INCLUDED
#define GAME_H_INCLUDED

// Stan gry zapisywany na dysk (Kapsuła Czasu)
typedef struct {
    int magic_number;   // Pieczęć 0x415343 ("ASC")
    int osadnik_x;
    int osadnik_y;
    int miasto_x;       // Miasto założone przez gracza klawiszem 'B'
    int miasto_y;
    int miasto_aktywne; // 1 = miasto już istnieje
} GameState;

// Jednostka żyjąca na stercie
typedef struct Unit {
    int x;
    int y;
    unsigned char* symbol_bitmap;
} Unit;

extern GameState state;
extern volatile int gold;        // Skarbiec Wodza

#endif
