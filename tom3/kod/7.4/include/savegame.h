// --- PLIK: include/savegame.h ---
// Zapis i odczyt stanu gry - od rozdziału 11.1 przez wirtualny system plików
#ifndef SAVEGAME_H_INCLUDED
#define SAVEGAME_H_INCLUDED

#include "game.h"

int game_save(const char* path, GameState* state);     // 1 = sukces
int game_load(const char* path, GameState* state);     // 1 = sukces

#endif
