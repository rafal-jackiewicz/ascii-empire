// --- PLIK: user/bunt_null.c ---
// Buntownik trzeci - a właściwie pechowiec: zwykły błąd programisty, pusty wskaźnik.

#include "ae.h"

struct Plan {
    int target_x;
    int target_y;
};

int main(void) {
    ae_log("Sprawdzam plan podróży.");
    volatile struct Plan* plan = 0; // Ktoś zapomniał przydzielić pamięć na plan
    plan->target_x = 7;
    ae_log("Plan gotowy.");
    return 0;
}
