// --- PLIK: include/economy.h ---
// Kopalnia i mennica: dwa wątki połączone magazynem o ograniczonej pojemności
#ifndef ECONOMY_H_INCLUDED
#define ECONOMY_H_INCLUDED

#define STORE_CAPACITY 4            // Magazyn mieści cztery bryły rudy

void economy_start();               // Uruchamia wątki kopalni i mennicy
int economy_ore_in_store();         // Ile brył leży teraz w magazynie

#endif
