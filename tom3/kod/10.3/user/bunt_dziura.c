// --- PLIK: user/bunt_dziura.c ---
// Buntownik piąty, pierwszy 64-bitowy: sięga pod adres, który NIE ISTNIEJE.
// Procesor x86-64 używa 48 bitów adresu. Ważne są tylko adresy, w których bity 48-63
// powtarzają bit 47 - czyli dolna połowa (do 0x00007FFFFFFFFFFF) i górna (od 0xFFFF800000000000).
// Wszystko pomiędzy to "dziura". Tam nie ma czego szukać w tablicach stron.
#include "ae.h"

int main(void) {
    ae_log("Zajrzę o jeden bajt za koniec mojej połowy świata.");
    volatile unsigned int* hole = (volatile unsigned int*)0x0000800000000000ul;
    *hole = 1;
    ae_log("Udało się!");
    return 0;
}
