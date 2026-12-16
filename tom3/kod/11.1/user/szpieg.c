// --- PLIK: user/szpieg.c ---
// Szpieg: program, który sam nie łamie żadnej reguły procesora. Nie dotyka pamięci jądra,
// nie wykonuje zakazanych rozkazów. Prosi tylko grzecznie o usługę "gdzie jestem?" -
// i jako miejsce na odpowiedź podaje adres leżący W ŚRODKU KODU JĄDRA.
// Jeśli jądro posłucha, własnymi rękami nadpisze swoje instrukcje.

#include "ae.h"

// Pod tym adresem zaczyna się kod jądra (wynika to wprost ze skryptu Linkera, linker.ld)
#define KERNEL_CODE ((int*)0xFFFF800000101000ul)

int main(void) {
    ae_log("Poproszę o moje współrzędne. Odpowiedź proszę wpisać... o, tutaj.");

    // Osiem kolejnych par liczb w sam początek kodu jądra
    for (int i = 0; i < 8; i++) {
        ae_where(KERNEL_CODE + 2 * i, KERNEL_CODE + 2 * i + 1);
    }

    ae_log("Dziękuję. Miłego dnia.");
    return 0;
}
