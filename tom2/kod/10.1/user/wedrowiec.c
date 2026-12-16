// --- PLIK: user/wedrowiec.c ---
// Wędrowiec: pierwszy program użytkownika napisany w C.
// Chodzi po okolicy w losowych kierunkach i co kilkanaście kroków zakłada osadę.
// Nie zna żadnej funkcji jądra - wszystko, co robi w świecie gry, robi przez int 0x80.

#include "ae.h"

// Własny generator liczb pseudolosowych: program nie ma dostępu do tego z jądra
static unsigned int seed = 2463534242u;
static unsigned int random_number(void) {
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return seed;
}

static const int step_x[4] = {  0, 0, -1, 1 };     // DIR_NORTH, DIR_SOUTH, DIR_WEST, DIR_EAST
static const int step_y[4] = { -1, 1,  0, 0 };

void main(void) {
    ae_log("Ruszam w drogę.");

    // Każdy wędrowiec to ten sam program, więc bez tej linii wszyscy losowaliby te same
    // kierunki. Domieszka z zegara sprawia, że każdy pójdzie inną drogą.
    seed ^= ae_ticks() * 2654435761u;

    int steps = 0;
    while (1) {
        int direction = (int)(random_number() % 4);

        // Najpierw patrzymy, potem idziemy: do wody ani w góry się nie pchamy
        int land = ae_look(step_x[direction], step_y[direction]);
        if (land < 0 || land == LAND_OCEAN || land == LAND_MOUNTAIN) continue;

        if (!ae_move(direction)) continue;
        steps++;
        *AE_NOTEBOOK = (unsigned int)steps;     // Liczbę kroków zapisujemy w notatniku

        // Co 15 kroków próbujemy założyć osadę
        if (steps % 15 == 0) {
            if (ae_build()) ae_log("Założyłem osadę.");
            else            ae_log("Tu już coś stoi - idę dalej.");
        }
    }
}
