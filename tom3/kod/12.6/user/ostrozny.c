// --- PLIK: user/ostrozny.c ---
// Sztuczna inteligencja "ostrożna": trzyma się blisko domu i buduje gęsto.
// Zapamiętuje miejsce startu; gdy oddali się o więcej niż 6 pól, zawraca.
// Osadę stawia tylko tam, gdzie żadne z czterech sąsiednich pól nie jest zabudowane.
// Po 25 sekundach kończy pracę i zwraca liczbę osad.

#include "ae.h"

#define MAX_DISTANCE 6
#define ROUND_TICKS 2500             // Runda trwa 25 sekund

static int home_x, home_y;

// Kierunek, który przybliża do domu (albo -1, gdy stoimy w domu)
static int direction_home(int x, int y) {
    int dx = home_x - x, dy = home_y - y;
    if (dx == 0 && dy == 0) return -1;
    if (ae_abs(dx) > ae_abs(dy)) return dx > 0 ? DIR_EAST : DIR_WEST;
    return dy > 0 ? DIR_SOUTH : DIR_NORTH;
}

// Czy któreś z czterech sąsiednich pól jest już zabudowane?
static int neighbour_built(void) {
    for (int direction = 0; direction < 4; direction++) {
        int land = ae_look(ae_step_x[direction], ae_step_y[direction]);
        if (land >= 0 && (land & LOOK_BUILDING)) return 1;
    }
    return 0;
}

int main(void) {
    ae_where(&home_x, &home_y);
    ae_printf("Ostrożny: zakładam dom na polu (%d, %d) i nie odejdę dalej niż %d pól.", home_x, home_y, MAX_DISTANCE);

    int steps = 0, settlements = 0;
    unsigned int start = ae_ticks();
    while (ae_ticks() - start < ROUND_TICKS) {
        int x, y;
        ae_where(&x, &y);

        // Za daleko? Wracamy w stronę domu. W przeciwnym razie krok w losową stronę.
        int direction;
        if (ae_abs(x - home_x) + ae_abs(y - home_y) > MAX_DISTANCE) direction = direction_home(x, y);
        else direction = ae_random_below(4);

        if (direction < 0 || !ae_can_enter(direction)) direction = ae_random_below(4);
        if (!ae_can_enter(direction) || !ae_move(direction)) continue;
        steps++;
        *AE_NOTEBOOK = (unsigned int)settlements;

        if (steps % 4 == 0 && !neighbour_built() && ae_build()) {
            settlements++;
            ae_printf("Ostrożny: osada nr %d (krok %d).", settlements, steps);
        }
    }

    ae_printf("Ostrożny: koniec rundy, mam %d osad.", settlements);
    return settlements;         // Wynik rundy oddajemy jako kod zakończenia programu
}
