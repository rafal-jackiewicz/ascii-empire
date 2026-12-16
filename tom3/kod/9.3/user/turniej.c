// --- PLIK: user/turniej.c ---
// Turniej: program, który uruchamia inne programy.
// Wystawia do walki dwie sztuczne inteligencje, czeka, aż obie skończą rundę,
// i ogłasza zwycięzcę. Sam nie robi w świecie gry nic - jest sędzią.

#include "ae.h"

int main(void) {
    ae_announce("Turniej! Ostrożny kontra agresywny: kto założy więcej osad w 25 sekund?");

    int careful = ae_spawn("ostrozny");
    int bold = ae_spawn("agresywny");
    if (careful == 0 || bold == 0) {
        ae_printf("Sędzia: nie udało się wystawić zawodników (%d, %d).", careful, bold);
        return 1;
    }
    ae_printf("Sędzia: zawodnicy na starcie, programy nr %d i %d.", careful, bold);

    // ae_wait usypia sędziego do końca pracy wskazanego programu i zwraca jego kod zakończenia -
    // u nas: liczbę osad. Kolejność czekania nie ma znaczenia: kto skończył wcześniej, poczeka na nas.
    int careful_score = ae_wait(careful);
    int bold_score = ae_wait(bold);

    char verdict[100];
    if (careful_score < 0 || bold_score < 0) {
        ae_snprintf(verdict, sizeof(verdict), "Turniej przerwany: któryś zawodnik nie dotrwał do końca.");
    } else if (careful_score == bold_score) {
        ae_snprintf(verdict, sizeof(verdict), "Turniej: remis, po %d osad!", careful_score);
    } else {
        ae_snprintf(verdict, sizeof(verdict), "Turniej: ostrożny %d osad, agresywny %d osad - wygrywa %s!",
                    careful_score, bold_score, careful_score > bold_score ? "ostrożny" : "agresywny");
    }
    ae_announce(verdict);
    ae_printf("Sędzia: %s", verdict);
    return 0;
}
