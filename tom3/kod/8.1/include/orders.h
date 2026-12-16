// --- PLIK: include/orders.h ---
// Rozkazy pisane w Kancelarii: wiersz poleceń gry
#ifndef ORDERS_H_INCLUDED
#define ORDERS_H_INCLUDED

// Wykonuje rozkaz. Zwraca 1, jeśli go zrozumiano. Krótką odpowiedź (do kroniki) wpisuje do reply.
int orders_execute(const char* text, char* reply, int reply_size);

#endif
