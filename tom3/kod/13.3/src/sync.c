// --- PLIK: src/sync.c ---
// Pieczęć i Klucz: spinlock, muteks i semafor (z wykrywaniem zakleszczeń)

#include "irq.h"
#include "panic.h"
#include "task.h"
#include "kprintf.h"
#include "timer.h"
#include "monitor.h"
#include "cpu.h"
#include "sync.h"
#include "smp.h"

// SPINLOCK na wiele procesorów.
// W tomie 2 zajęta blokada oznaczała błąd w programie (jeden procesor, przerwania wyłączone - nikt
// nie mógł jej zwolnić), więc zgłaszaliśmy panikę. Teraz zajęta blokada to rzecz zwyczajna: trzyma ją
// inny procesor i za chwilę odda. Wreszcie robimy to, od czego spinlock wziął nazwę: kręcimy się w pętli.
// Jeden błąd nadal umiemy rozpoznać: gdy blokadę trzyma TEN SAM procesor, nikt jej nie zwolni.
void spin_lock(Spinlock* lock) {
    unsigned long flags = irq_save();        // 1. Na tym procesorze nikt nas teraz nie wywłaszczy
    int me = cpu_index() + 1;
    if (lock->locked && lock->cpu == me) {
        panic("spin_lock: ten sam procesor zakłada blokadę drugi raz");
    }
    while (atomic_exchange(&lock->locked, 1) != 0) {                // 2. Czekamy na inne procesory
        tlb_poll();                         //    ...a czekając, spełniamy prośby o unieważnienie TLB (patrz ipi.c)
        cpu_pause();
    }
    lock->cpu = me;
    lock->saved_flags = flags;
}

void spin_unlock(Spinlock* lock) {
    unsigned long flags = lock->saved_flags; // Czytamy, ZANIM oddamy blokadę następnemu
    lock->cpu = 0;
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
    unsigned int flags = sched_enter();     // Samego muteksu też trzeba pilnować - i to przed wszystkimi procesorami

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

    sched_leave(flags);                     // Sekcja krytyczna biegnie z WŁĄCZONYMI przerwaniami
}

void mutex_unlock(Mutex* mutex) {
    unsigned int flags = sched_enter();
    if (mutex->owner != task_current()) panic("mutex_unlock: muteks zwalnia ktoś, kto go nie trzyma");

    mutex->locked = 0;
    mutex->owner = 0;
    wait_queue_wake_one(&mutex->waiters);   // Budzimy pierwszego z kolejki (jeśli ktoś czeka)

    sched_leave(flags);
}

void sem_init(Semaphore* semaphore, int count) {
    semaphore->count = count;
    semaphore->waiters.head = 0;
    semaphore->waiters.tail = 0;
}

void sem_down(Semaphore* semaphore) {
    unsigned int flags = sched_enter();
    while (semaphore->count == 0) {         // Nic nie ma: śpimy, aż ktoś podniesie semafor
        wait_queue_sleep(&semaphore->waiters);
    }
    semaphore->count--;
    sched_leave(flags);
}

void sem_up(Semaphore* semaphore) {
    unsigned int flags = sched_enter();
    semaphore->count++;
    wait_queue_wake_one(&semaphore->waiters);
    sched_leave(flags);
}
