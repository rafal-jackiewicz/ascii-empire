// --- PLIK: user/spirala.c ---
// Sztuczna inteligencja "spirala": obchodzi dom coraz szerszym kwadratem i stawia osadę
// co trzeci krok - o ile obok nic jeszcze nie stoi. Gdy trafi na przeszkodę, skręca wcześniej.
// Tego zawodnika nie ma wśród modułów GRUB-a: istnieje wyłącznie jako plik na dysku.

#include "ae.h"

#define ROUND_TICKS 2500             // Runda trwa 25 sekund

static int neighbour_built(void) {
    for (int direction = 0; direction < 4; direction++) {
        int land = ae_look(ae_step_x[direction], ae_step_y[direction]);
        if (land >= 0 && (land & LOOK_BUILDING)) return 1;
    }
    return 0;
}

int main(void) {
    // Kolejność boków spirali: wschód, południe, zachód, północ
    static const int turn_order[4] = { DIR_EAST, DIR_SOUTH, DIR_WEST, DIR_NORTH };
    int side = 0;                    // Który bok kwadratu właśnie idziemy
    int side_length = 1;             // Ile kroków ma bieżący bok
    int done_on_side = 0;
    int steps = 0, settlements = 0, blocked = 0;

    ae_printf("Spirala: zaczynam obchód.");
    unsigned int start = ae_ticks();
    while (ae_ticks() - start < ROUND_TICKS) {
        int direction = turn_order[side % 4];
        if (ae_can_enter(direction) && ae_move(direction)) {
            steps++;
            done_on_side++;
            blocked = 0;
            *AE_NOTEBOOK = (unsigned int)settlements;
            if (steps % 3 == 0 && !neighbour_built() && ae_build()) settlements++;
        } else {
            done_on_side = side_length;         // Przeszkoda: ten bok uznajemy za skończony
            if (++blocked > 8) {                // Zamknięci ze wszystkich stron? Krok na oślep.
                ae_move(ae_random_below(4));
                blocked = 0;
            }
        }

        if (done_on_side >= side_length) {      // Koniec boku: skręt w prawo
            side++;
            done_on_side = 0;
            if (side % 2 == 0) side_length++;   // Co dwa boki spirala się poszerza
        }
    }

    ae_printf("Spirala: koniec rundy, mam %d osad po %d krokach.", settlements, steps);
    return settlements;
}
