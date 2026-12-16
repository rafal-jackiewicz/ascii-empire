// --- PLIK: src/sync.c ---
// Pieczęć i Klucz: spinlock, muteks i semafor (z wykrywaniem zakleszczeń)

#include "irq.h"
#include "panic.h"
#include "task.h"
#include "kprintf.h"
#include "timer.h"
#include "monitor.h"
#include "sync.h"

// Rozkaz xchg zamienia miejscami zawartość rejestru i komórki pamięci - i robi to
// NIEPODZIELNIE: żadne przerwanie ani inny procesor nie wciśnie się w środek.
// Wpisujemy 1 i dostajemy to, co było przedtem: 0 znaczy "blokada była wolna, jest nasza".
static inline int atomic_exchange(volatile int* place, int value) {
    __asm__ volatile("xchg %0, %1" : "+r" (value), "+m" (*place));
    return value;
}

void spin_lock(Spinlock* lock) {
    unsigned int flags = irq_save();        // 1. Nikt nas teraz nie wywłaszczy

    // 2. Próbujemy zająć blokadę. Na komputerze z wieloma procesorami kręcilibyśmy się
    //    tu w pętli ("spin"), aż drugi procesor ją zwolni. My mamy jeden procesor
    //    i wyłączone przerwania: jeśli blokada jest zajęta, to nikt jej już nie zwolni.
    if (atomic_exchange(&lock->locked, 1) != 0) {
        panic("spin_lock: blokada jest już zajęta - ten sam wątek zakłada ją drugi raz?");
    }
    lock->saved_flags = flags;
}

void spin_unlock(Spinlock* lock) {
    unsigned int flags = lock->saved_flags; // Czytamy, ZANIM oddamy blokadę następnemu
    lock->locked = 0;
    irq_restore(flags);
}

void mutex_init(Mutex* mutex, const char* name) {
    mutex->locked = 0;
    mutex->owner = 0;
    mutex->waiters.head = 0;
    mutex->waiters.tail = 0;
    mutex->name = name;
}

// WYKRYWANIE ZAKLESZCZENIA
// Zanim zaśniemy w kolejce do muteksu, idziemy po łańcuchu "kto na kogo czeka":
// muteks trzyma wątek A; A czeka na inny muteks; ten trzyma wątek B; B czeka na...
// Jeśli łańcuch wraca do NAS, to koło się zamknęło i nikt z niego nigdy nie wyjdzie.
static void check_for_deadlock(Mutex* wanted) {
    Task* me = task_current();
    Mutex* mutex = wanted;
    for (int depth = 0; depth < 16 && mutex != 0 && mutex->owner != 0; depth++) {
        Task* holder = mutex->owner;
        if (holder == me) {
            kprintf("[%u] ZAKLESZCZENIE! Wątek \"%s\" chce muteksu \"%s\", ale koło oczekiwań wraca do niego:\n",
                    global_ticks, me->name, wanted->name);
            // Wypisujemy całe koło, ogniwo po ogniwie
            Mutex* link = wanted;
            Task* waiter = me;
            do {
                kprintf("      \"%s\" czeka na \"%s\", który trzyma \"%s\"\n", waiter->name, link->name, link->owner->name);
                waiter = link->owner;
                link = (Mutex*)waiter->waiting_for;
            } while (waiter != me && link != 0);
            game_message("ZAKLESZCZENIE: \"%s\" i \"%s\" czekają na siebie nawzajem", me->name, wanted->owner->name);
            return;
        }
        mutex = (Mutex*)holder->waiting_for;
    }
}

void mutex_lock(Mutex* mutex) {
    unsigned int flags = irq_save();        // Samego muteksu też trzeba pilnować!

    if (mutex->locked) {
        task_current()->waiting_for = mutex;    // Zapisujemy, na co czekamy...
        check_for_deadlock(mutex);              // ...i sprawdzamy, czy to nie błędne koło
    }

    // Dopóki muteks jest zajęty, śpimy w jego kolejce. Pętla, a nie "if": po obudzeniu
    // może się okazać, że ktoś inny był szybszy i muteks znów jest zajęty.
    while (mutex->locked) {
        wait_queue_sleep(&mutex->waiters);
    }
    task_current()->waiting_for = 0;
    mutex->locked = 1;
    mutex->owner = task_current();

    irq_restore(flags);                     // Sekcja krytyczna biegnie z WŁĄCZONYMI przerwaniami
}

void mutex_unlock(Mutex* mutex) {
    unsigned int flags = irq_save();
    if (mutex->owner != task_current()) panic("mutex_unlock: muteks zwalnia ktoś, kto go nie trzyma");

    mutex->locked = 0;
    mutex->owner = 0;
    wait_queue_wake_one(&mutex->waiters);   // Budzimy pierwszego z kolejki (jeśli ktoś czeka)

    irq_restore(flags);
}

void sem_init(Semaphore* semaphore, int count) {
    semaphore->count = count;
    semaphore->waiters.head = 0;
    semaphore->waiters.tail = 0;
}

void sem_down(Semaphore* semaphore) {
    unsigned int flags = irq_save();
    while (semaphore->count == 0) {         // Nic nie ma: śpimy, aż ktoś podniesie semafor
        wait_queue_sleep(&semaphore->waiters);
    }
    semaphore->count--;
    irq_restore(flags);
}

void sem_up(Semaphore* semaphore) {
    unsigned int flags = irq_save();
    semaphore->count++;
    wait_queue_wake_one(&semaphore->waiters);
    irq_restore(flags);
}
