// --- PLIK: include/taxes.h ---
// Zgubione Monety: dwóch poborców wrzuca monety do jednego skarbca
#ifndef TAXES_H_INCLUDED
#define TAXES_H_INCLUDED

#define TAX_COINS 10000000            // Tyle monet przynosi każdy z dwóch poborców

void taxes_start();             // Klawisz K: uruchamia pobór podatków (w osobnych wątkach)

#endif
