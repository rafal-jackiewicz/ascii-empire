// --- PLIK: include/beacons.h ---
// Wieże sygnałowe: trzy wątki, trzy niezależnie migające światła
#ifndef BEACONS_H_INCLUDED
#define BEACONS_H_INCLUDED

void beacons_start(int capital_x, int capital_y);   // Stawia trzy wieże i uruchamia ich wątki
void beacons_draw();                                // Rysuje wieże; ogień tylko na tych, które akurat świecą

#endif
