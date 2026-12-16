// --- PLIK: user/bunt_stos.c ---
// Buntownik szósty: wpisuje rozkazy procesora do zmiennej na stosie i próbuje je wykonać.
// To szkielet klasycznego ataku: program dostaje "dane", które w rzeczywistości są kodem,
// a potem daje się namówić na skok pod ich adres. Od rozdziału 10.3 stos ma zakaz wykonywania.
#include "ae.h"

int main(void) {
    volatile unsigned char code[16];
    code[0] = 0xB8; code[1] = 0x07; code[2] = 0x00; code[3] = 0x00; code[4] = 0x00;    // mov eax, 7
    code[5] = 0xC3;                                                                    // ret
    ae_log("Mam na stosie własną funkcję. Wywołuję ją.");
    int (*injected)(void) = (int (*)(void))(unsigned long)code;
    int result = injected();
    ae_log(result == 7 ? "Udało się: kod ze stosu został wykonany!" : "Dziwne.");
    return 0;
}
