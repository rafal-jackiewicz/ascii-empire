// --- PLIK: user/bunt_cli.c ---
// Buntownik pierwszy: próbuje wyłączyć przerwania, czyli unieruchomić cały system.

#include "ae.h"

int main(void) {
    ae_log("Wyłączam przerwania. Od teraz procesor jest mój.");
    __asm__ volatile("cli");        // Rozkaz zastrzeżony dla pierścienia 0
    ae_log("Udało się!");           // Ta linia nie powinna się nigdy wykonać
    return 0;
}
