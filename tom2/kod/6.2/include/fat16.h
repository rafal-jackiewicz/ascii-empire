// --- PLIK: include/fat16.h ---
#ifndef FAT16_H_INCLUDED
#define FAT16_H_INCLUDED

#include "game.h"

extern int fat_gotowy;    // 1 = na dysku jest poprawny wolumin FAT16

void init_fat16();
int save_game_fat16(GameState* state_to_save);   // 1 = sukces
int load_game_fat16(GameState* state_to_load);   // 1 = sukces

#endif
