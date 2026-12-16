// --- PLIK: user/strateg.c ---
// Strateg: program, który prawie nie chodzi po mapie - on MYŚLI. Rozgląda się po okolicy
// (wywołania systemowe), a potem dla każdego z planów rozgrywa w głowie długą symulację
// (czyste obliczenia). Służy do pomiaru: czterech strategów na jednym procesorze kontra
// czterech na czterech.

#include "ae.h"

#define PLANS 48                    // Tyle planów rozważa
#define STEPS 10000000              // Tyle kroków ma symulacja jednego planu

int main(void) {
    unsigned int score = 0;
    for (int plan = 0; plan < PLANS; plan++) {
        // Rozpoznanie: 25 pól wokół wysłannika, każde to jedno wywołanie systemowe
        unsigned int land = 0;
        for (int dy = -2; dy <= 2; dy++) {
            for (int dx = -2; dx <= 2; dx++) {
                int look = ae_look(dx, dy);
                if (look >= 0) land += (unsigned int)look & 0x0F;
            }
        }

        // "Symulacja": generator liczb pseudolosowych kręcony w kółko. Wynik nie ma znaczenia -
        // ważne, że procesor ma zajęcie, a program nie prosi w tym czasie jądra o nic.
        unsigned int state = land + (unsigned int)plan;
        for (int i = 0; i < STEPS; i++) {
            state = state * 1664525u + 1013904223u;
            score += state >> 28;
        }
    }
    return (int)(score % 100);
}
