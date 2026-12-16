// --- PLIK: user/bunt_jadro.c ---
// Buntownik drugi: próbuje własnoręcznie nadpisać kod jądra.

#include "ae.h"

int main(void) {
    ae_log("Poprawię jądru kilka instrukcji.");
    volatile unsigned int* kernel_code = (volatile unsigned int*)0xFFFF800000101000ul;
    *kernel_code = 0xDEADBEEF;      // Strona istnieje, ale nie ma bitu "użytkownik"
    ae_log("Udało się!");
    return 0;
}
