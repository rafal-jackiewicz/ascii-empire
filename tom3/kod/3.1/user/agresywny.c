// --- PLIK: user/agresywny.c ---
// Sztuczna inteligencja "agresywna": maszeruje prosto przed siebie, dopóki coś jej nie
// zatrzyma, i co pięć kroków stawia osadę - gdziekolwiek, byle dalej.

#include "ae.h"

int main(void) {
    int direction = ae_random_below(4);
    ae_printf("Agresywny: wyruszam na podbój, kierunek %d.", direction);

    int steps = 0, settlements = 0;
    unsigned int start = ae_ticks();
    while (ae_ticks() - start < 2500) {          // Runda trwa 25 sekund
        // Przeszkoda? Skręcamy w losową stronę i próbujemy dalej.
        if (!ae_can_enter(direction) || !ae_move(direction)) {
            direction = ae_random_below(4);
            continue;
        }
        steps++;
        *AE_NOTEBOOK = (unsigned int)settlements;

        // Z rzadka zmieniamy kierunek bez powodu - żeby nie chodzić w kółko po tej samej linii
        if (ae_random_below(12) == 0) direction = ae_random_below(4);

        if (steps % 5 == 0 && ae_build()) {
            settlements++;
            if (settlements % 5 == 0) {
                int x, y;
                ae_where(&x, &y);
                ae_printf("Agresywny: już %d osad, jestem na polu (%d, %d).", settlements, x, y);
            }
        }
    }

    ae_printf("Agresywny: koniec rundy, mam %d osad.", settlements);
    return settlements;
}
