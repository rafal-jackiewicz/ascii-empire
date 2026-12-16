// --- PLIK: src/taxes.c ---
// Zgubione Monety - i trzy sposoby na to, by ich nie gubić.
// Dwa wątki (poborcy) wrzucają po 10 milionów monet do wspólnego skarbca. Skarbnik
// powtarza pobór trzy razy: bez żadnej ochrony, ze spinlockiem i z muteksem.

#include "kprintf.h"
#include "timer.h"
#include "task.h"
#include "sync.h"
#include "monitor.h"
#include "taxes.h"

#define MODE_NONE     0     // Bez ochrony
#define MODE_SPINLOCK 1     // Skarbiec pod spinlockiem
#define MODE_MUTEX    2     // Skarbiec pod muteksem

static volatile unsigned int treasury;      // Wspólny skarbiec testowy
static Semaphore collectors_back;           // Każdy poborca po powrocie podnosi ten semafor
static volatile int test_running = 0;
static volatile int mode;                   // Sposób ochrony w bieżącej próbie

static Spinlock treasury_spinlock = SPINLOCK_INIT;
static Mutex treasury_mutex;

// Doliczenie jednej monety do stanu z księgi. Atrybut "noinline" zabrania kompilatorowi
// wklejenia tej funkcji w miejsce wywołania - chcemy, żeby to było prawdziwe wywołanie.
static unsigned int __attribute__((noinline)) add_coin(unsigned int balance) {
    return balance + 1;
}

// Trzy kroki, których nie wolno rozdzielić: SEKCJA KRYTYCZNA
static void deposit_coin() {
    unsigned int balance = treasury;        // 1. Poborca czyta stan skarbca z księgi
    balance = add_coin(balance);            // 2. Dolicza swoją monetę
    treasury = balance;                     // 3. Wpisuje nowy stan do księgi
}

// WĄTEK POBORCY
static void collector_thread(void* arg) {
    (void)arg;
    for (unsigned int i = 0; i < TAX_COINS; i++) {
        if (mode == MODE_SPINLOCK) {
            spin_lock(&treasury_spinlock);
            deposit_coin();
            spin_unlock(&treasury_spinlock);
        } else if (mode == MODE_MUTEX) {
            mutex_lock(&treasury_mutex);
            deposit_coin();
            mutex_unlock(&treasury_mutex);
        } else {
            deposit_coin();                 // Bez ochrony: kto pierwszy, ten lepszy
        }
    }
    sem_up(&collectors_back);               // Melduję powrót
}

// Jedna próba: dwóch poborców, wybrany sposób ochrony. Zwraca liczbę zgubionych monet.
static unsigned int run_collection(int protection, const char* description) {
    mode = protection;
    treasury = 0;
    sem_init(&collectors_back, 0);
    unsigned int start_tick = global_ticks;

    task_create("poborca 1", collector_thread, (void*)0);
    task_create("poborca 2", collector_thread, (void*)1);

    // Czekamy na obu poborców. Zamiast budzić się co 20 ms i sprawdzać, opuszczamy semafor
    // dwa razy: skarbnik śpi dokładnie do chwili, w której wraca poborca.
    sem_down(&collectors_back);
    sem_down(&collectors_back);

    unsigned int expected = 2 * TAX_COINS;
    unsigned int lost = expected - treasury;
    kprintf("      %-13s w skarbcu %9u z %u monet, zgubiono %8u, czas %5u ms\n",
            description, treasury, expected, lost, (global_ticks - start_tick) * 10);
    return lost;
}

// WĄTEK SKARBNIKA: trzy próby, jedna po drugiej
static void treasurer_thread(void* arg) {
    (void)arg;
    kprintf("[%u] Podatki: dwóch poborców, po %u monet każdy, trzy sposoby ochrony skarbca\n", global_ticks, TAX_COINS);

    unsigned int lost_none = run_collection(MODE_NONE, "bez ochrony:");
    unsigned int lost_spin = run_collection(MODE_SPINLOCK, "spinlock:");
    unsigned int lost_mutex = run_collection(MODE_MUTEX, "muteks:");

    kprintf("[%u] Podatki: koniec\n", global_ticks);
    game_message("Zgubione monety - bez ochrony: %u, spinlock: %u, muteks: %u", lost_none, lost_spin, lost_mutex);
    test_running = 0;
}

void taxes_start() {
    if (test_running) return;           // Poprzedni pobór jeszcze trwa
    test_running = 1;
    mutex_init(&treasury_mutex, "skarbiec");
    task_create("skarbnik", treasurer_thread, 0);
}
