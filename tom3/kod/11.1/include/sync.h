// --- PLIK: include/sync.h ---
// Pieczęć i Klucz: blokady, dzięki którym wątki nie wchodzą sobie w drogę
#ifndef SYNC_H_INCLUDED
#define SYNC_H_INCLUDED
#include "types.h"

#include "task.h"

// ---------------------------------------------------------------------
// SPINLOCK ("blokada pętlowa"): dla sekcji trwających kilka-kilkanaście rozkazów.
// Na czas trzymania blokady przerwania są wyłączone, więc nikt nas nie wywłaszczy.
// Wolno go używać także w procedurach przerwań i wyjątków.
// ---------------------------------------------------------------------
typedef struct {
    volatile int locked;        // 0 = wolna, 1 = zajęta
    unsigned long saved_flags;  // Stan przerwań sprzed założenia blokady
    int cpu;                    // Który procesor ją trzyma (numer + 1; 0 = nikt)
} Spinlock;

#define SPINLOCK_INIT { 0, 0, 0 }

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

// ---------------------------------------------------------------------
// SEMAFOR: licznik z kolejką. Opuszczenie (down) zmniejsza licznik o 1, a gdy licznik
// wynosi 0 - usypia wątek, aż ktoś go podniesie. Podniesienie (up) zwiększa licznik
// i budzi jednego czekającego. W odróżnieniu od muteksu semafor nie ma właściciela:
// podnieść może go zupełnie inny wątek niż ten, który go opuścił.
// ---------------------------------------------------------------------
typedef struct {
    int count;                  // Ile "sztuk" jest dostępnych
    WaitQueue waiters;          // Kolejka wątków czekających, aż licznik będzie większy od zera
} Semaphore;

void sem_init(Semaphore* semaphore, int count);
void sem_down(Semaphore* semaphore);
void sem_up(Semaphore* semaphore);

#endif
