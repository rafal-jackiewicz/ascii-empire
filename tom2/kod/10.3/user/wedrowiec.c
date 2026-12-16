// --- PLIK: user/wedrowiec.c ---
// Wędrowiec: chodzi po okolicy w losowych kierunkach i co kilkanaście kroków zakłada osadę.
// Wersja korzystająca z biblioteki libae - porównaj z tą z rozdziału 9.2.

#include "ae.h"

void main(void) {
    ae_printf("Ruszam w drogę.");

    int steps = 0, settlements = 0;
    while (1) {
        int direction = ae_random_below(4);
        if (!ae_can_enter(direction)) continue;     // Najpierw patrzymy, potem idziemy
        if (!ae_move(direction)) continue;
        steps++;
        *AE_NOTEBOOK = (unsigned int)steps;         // Liczbę kroków zapisujemy w notatniku

        if (steps % 15 == 0 && ae_build()) {
            int x, y;
            ae_where(&x, &y);
            settlements++;
            ae_printf("Osada nr %d na polu (%d, %d), za mną %d kroków.", settlements, x, y, steps);
        }
    }
}
