// --- PLIK: user/bunt_kod.c ---
// Buntownik czwarty: próbuje przepisać WŁASNY kod w trakcie działania.
// Od rozdziału 10.2 segment z kodem jest wczytywany jako "tylko do odczytu".

#include "ae.h"

int main(void) {
    ae_log("Przerobię swoją funkcję main na coś ciekawszego.");
    volatile unsigned char* my_code = (volatile unsigned char*)main;
    my_code[0] = 0xC3;              // 0xC3 to rozkaz ret
    ae_log("Udało się!");
    return 0;
}
