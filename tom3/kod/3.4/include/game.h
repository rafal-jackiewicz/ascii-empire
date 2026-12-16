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

// Położenie Stolicy i pierwszego Barbarzyńcy (numery pól mapy)
#define CAPITAL_X 520
#define CAPITAL_Y 500
#define ENEMY_START_X 500
#define ENEMY_START_Y 488

extern GameState state;
extern volatile int gold;        // Skarbiec Wodza (czytać wolno każdemu, zmieniać - tylko przez gold_add)

// Dodaje (albo, dla liczby ujemnej, odejmuje) złoto. Bezpieczne dla wielu wątków.
void gold_add(int amount);

#endif
