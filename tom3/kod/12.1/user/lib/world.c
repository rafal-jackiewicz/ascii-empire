// --- PLIK: user/lib/world.c ---
// Elementarz: liczby losowe i pomocnicy do chodzenia po mapie

#include "ae.h"

const int ae_step_x[4] = {  0, 0, -1, 1 };     // DIR_NORTH, DIR_SOUTH, DIR_WEST, DIR_EAST
const int ae_step_y[4] = { -1, 1,  0, 0 };

// Generator xorshift. Stan to zmienna globalna biblioteki - ale każdy program ma własną
// kopię biblioteki we własnej przestrzeni adresowej, więc programy sobie nie przeszkadzają.
static unsigned int random_state = 0;

unsigned int ae_random(void) {
    if (random_state == 0) {
        // Pierwsze użycie: ziarno z zegara systemu, żeby każdy program losował inaczej
        random_state = ae_ticks() * 2654435761u + 2463534242u;
    }
    random_state ^= random_state << 13;
    random_state ^= random_state >> 17;
    random_state ^= random_state << 5;
    return random_state;
}

int ae_random_below(int limit) {
    return (int)(ae_random() % (unsigned int)limit);
}

int ae_can_enter(int direction) {
    int land = ae_look(ae_step_x[direction], ae_step_y[direction]);
    if (land < 0) return 0;                     // Poza światem albo poza zasięgiem wzroku
    land &= ~LOOK_BUILDING;                     // Budynek nie przeszkadza w chodzeniu
    return land != LAND_OCEAN && land != LAND_MOUNTAIN;
}
