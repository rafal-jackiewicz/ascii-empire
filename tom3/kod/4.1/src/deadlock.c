// --- PLIK: src/deadlock.c ---
// Dwaj posłowie i dwie pieczęcie: pokaz zakleszczenia (deadlock).
// Żeby podpisać traktat, poseł potrzebuje OBU pieczęci naraz: królewskiej i kanclerskiej.
// Runda 1: obaj posłowie sięgają po pieczęcie w tej samej kolejności - wszystko działa.
// Runda 2: każdy zaczyna od innej pieczęci - i obaj stoją do końca świata.

#include "kprintf.h"
#include "timer.h"
#include "task.h"
#include "sync.h"
#include "monitor.h"
#include "deadlock.h"

static Mutex royal_seal;                // Pieczęć królewska
static Mutex chancellor_seal;           // Pieczęć kanclerska
static Semaphore envoy_returned;        // Poseł, który podpisał traktat, podnosi ten semafor
static volatile int demo_shown = 0;

// Poseł bierze dwie pieczęcie we wskazanej kolejności, podpisuje i oddaje obie
typedef struct {
    Mutex* first;
    Mutex* second;
} EnvoyOrders;

static void envoy_thread(void* arg) {
    EnvoyOrders* orders = (EnvoyOrders*)arg;

    mutex_lock(orders->first);
    sleep(10);                          // Droga po drugą pieczęć zajmuje chwilę (100 ms)
    mutex_lock(orders->second);

    sleep(10);                          // Podpisywanie traktatu

    mutex_unlock(orders->second);
    mutex_unlock(orders->first);
    sem_up(&envoy_returned);            // Melduję wykonanie zadania
}

// Rozkazy dla posłów. Muszą żyć dłużej niż funkcja, która tworzy wątki - stąd "static".
static EnvoyOrders same_order[2];
static EnvoyOrders opposite_order[2];

static void chancellor_thread(void* arg) {
    (void)arg;
    mutex_init(&royal_seal, "pieczęć królewska");
    mutex_init(&chancellor_seal, "pieczęć kanclerska");
    sem_init(&envoy_returned, 0);

    // --- RUNDA 1: ustalona kolejność - najpierw królewska, potem kanclerska ---
    same_order[0].first = &royal_seal;  same_order[0].second = &chancellor_seal;
    same_order[1].first = &royal_seal;  same_order[1].second = &chancellor_seal;
    kprintf("[%u] Pieczęcie, runda 1: obaj posłowie biorą najpierw królewską, potem kanclerską\n", global_ticks);
    task_create("poseł 1", envoy_thread, &same_order[0]);
    task_create("poseł 2", envoy_thread, &same_order[1]);
    sem_down(&envoy_returned);          // Czekamy na pierwszego...
    sem_down(&envoy_returned);          // ...i na drugiego. Bez żadnego odpytywania w pętli!
    kprintf("[%u] Pieczęcie, runda 1: obaj posłowie wrócili z podpisanymi traktatami\n", global_ticks);

    // --- RUNDA 2: każdy zaczyna od innej pieczęci ---
    opposite_order[0].first = &royal_seal;       opposite_order[0].second = &chancellor_seal;
    opposite_order[1].first = &chancellor_seal;  opposite_order[1].second = &royal_seal;
    kprintf("[%u] Pieczęcie, runda 2: poseł 1 zaczyna od królewskiej, poseł 2 od kanclerskiej\n", global_ticks);
    task_create("poseł 1", envoy_thread, &opposite_order[0]);
    task_create("poseł 2", envoy_thread, &opposite_order[1]);

    // Tym razem nie czekamy na semaforze - czekalibyśmy wiecznie. Dajemy posłom trzy sekundy.
    sleep(300);
    kprintf("[%u] Pieczęcie, runda 2: minęły 3 sekundy, żaden poseł nie wrócił. Będą tak stać do wyłączenia komputera.\n", global_ticks);
}

void deadlock_demo_start() {
    if (demo_shown) {
        game_message("Posłowie z poprzedniego pokazu nadal stoją zakleszczeni - spójrz na listę wątków.");
        return;
    }
    demo_shown = 1;
    task_create("kanclerz", chancellor_thread, 0);
}
