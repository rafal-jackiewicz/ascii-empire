// --- PLIK: user/krotki.c ---
// Program o najkrótszym życiu: pyta o swoje położenie i kończy się z kodem 7.
// Służy do testu sprzątania - uruchamiamy go dziesiątki razy z rzędu.

#include "ae.h"

int main(void) {
    int x, y;
    ae_where(&x, &y);
    return 7;
}
