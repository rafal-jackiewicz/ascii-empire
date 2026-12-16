// --- PLIK: include/sync.h ---
// Pieczęć i Klucz: blokady, dzięki którym wątki nie wchodzą sobie w drogę
#ifndef SYNC_H_INCLUDED
#define SYNC_H_INCLUDED

#include "task.h"

// ---------------------------------------------------------------------
// SPINLOCK ("blokada pętlowa"): dla sekcji trwających kilka-kilkanaście rozkazów.
// Na czas trzymania blokady przerwania są wyłączone, więc nikt nas nie wywłaszczy.
// Wolno go używać także w procedurach przerwań i wyjątków.
// ---------------------------------------------------------------------
typedef struct {
    volatile int locked;        // 0 = wolna, 1 = zajęta
    unsigned int saved_flags;   // Stan przerwań sprzed założenia blokady
} Spinlock;

#define SPINLOCK_INIT { 0, 0 }

void spin_lock(Spinlock* lock);
void spin_unlock(Spinlock* lock);

// ---------------------------------------------------------------------
// MUTEKS: dla sekcji dłuższych. Wątek, który zastanie muteks zajęty, nie kręci się
// w kółko, tylko zasypia w kolejce i oddaje procesor. Przerwania pozostają włączone.
// NIE wolno go używać w procedurach przerwań - one nie mogą zasnąć.
// ---------------------------------------------------------------------
typedef struct {
    int locked;                 // 0 = wolny, 1 = zajęty
    Task* owner;                // Kto go trzyma
    WaitQueue waiters;          // Kolejka wątków czekających na zwolnienie
    const char* name;           // Nazwa do raportów
} Mutex;

void mutex_init(Mutex* mutex, const char* name);
void mutex_lock(Mutex* mutex);
void mutex_unlock(Mutex* mutex);

#endif
