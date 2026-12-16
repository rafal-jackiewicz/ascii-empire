// --- PLIK: src/workers.c ---
// Rachmistrze (klawisz C): czterech urzędników liczy liczby pierwsze, każdy w swoim przedziale.
// Najpierw wszyscy pracują na procesorze 0, potem każdy na innym. Stoper pokaże, ile zyskaliśmy.
// Zadanie jest dobrane tak, by wątki nie miały ŻADNYCH wspólnych danych - to najłatwiejszy
// przypadek równoległości. Trudniejsze czekają w rozdziale 2.3.

#include "kprintf.h"
#include "timer.h"
#include "task.h"
#include "sync.h"
#include "hpet.h"
#include "monitor.h"
#include "cpu.h"
#include "smp.h"

#define WORKERS 4
#define RANGE   400000                  // Każdy rachmistrz sprawdza tyle kolejnych liczb

typedef struct {
    unsigned int from;                  // Początek przedziału
    volatile unsigned int found;        // Ile liczb pierwszych znalazł
    volatile int ran_on;                // Na którym procesorze skończył pracę
} Job;

static Job jobs[WORKERS];
static Semaphore finished;              // Każdy rachmistrz podnosi go, gdy skończy
static volatile int running = 0;

// Sprawdzanie przez dzielenie: powolne, ale proste i obciąża wyłącznie procesor
static int is_prime(unsigned int n) {
    if (n < 2) return 0;
    for (unsigned int d = 2; d * d <= n; d++) if (n % d == 0) return 0;
    return 1;
}

static void worker_thread(void* arg) {
    Job* job = (Job*)arg;
    unsigned int found = 0;
    for (unsigned int n = job->from; n < job->from + RANGE; n++) found += is_prime(n);
    job->found = found;
    job->ran_on = task_current()->on_cpu;
    sem_up(&finished);
}

// Jedna runda: 'spread' = 0 - wszyscy na procesorze 0; 1 - każdy na innym
static unsigned int run_round(int spread, unsigned int* total) {
    static const char* names[WORKERS] = { "rachmistrz 1", "rachmistrz 2", "rachmistrz 3", "rachmistrz 4" };
    sem_init(&finished, 0);
    unsigned long long start_ns = hpet_now_ns();
    unsigned int start_tick = global_ticks;
    for (int i = 0; i < WORKERS; i++) {
        jobs[i].from = 1000000 + i * RANGE;
        jobs[i].found = 0;
        Task* task = task_create(names[i], worker_thread, &jobs[i]);
        if (task != 0 && spread) task_set_cpu(task, i % (int)cpus_online);
    }
    for (int i = 0; i < WORKERS; i++) sem_down(&finished);
    *total = 0;
    for (int i = 0; i < WORKERS; i++) *total += jobs[i].found;
    if (hpet_present) return (unsigned int)((hpet_now_ns() - start_ns) / 1000000);
    return (global_ticks - start_tick) * 10;
}

static void coordinator_thread(void* arg) {
    (void)arg;
    unsigned int found_a, found_b;
    kprintf("[%u] Rachmistrze: %d wątki po %u liczb, pracujących procesorów: %u\n", global_ticks, WORKERS, RANGE, cpus_online);

    unsigned int ms_one = run_round(0, &found_a);
    kprintf("      wszyscy na procesorze 0:   %5u ms, znaleziono %u liczb pierwszych\n", ms_one, found_a);

    unsigned int ms_many = run_round(1, &found_b);
    kprintf("      każdy na innym procesorze: %5u ms, znaleziono %u liczb pierwszych (procesory:", ms_many, found_b);
    for (int i = 0; i < WORKERS; i++) kprintf(" %d", jobs[i].ran_on);
    kprintf(")\n");

    if (ms_many == 0) ms_many = 1;
    unsigned int speedup = ms_one * 100 / ms_many;
    kprintf("[%u] Rachmistrze: przyspieszenie %u.%02u raza; wyniki %s\n", global_ticks, speedup / 100, speedup % 100,
            found_a == found_b ? "zgodne" : "RÓŻNE - BŁĄD!");
    game_message("Rachmistrze: %u ms na jednym procesorze, %u ms na %u - przyspieszenie %u.%02u raza",
                 ms_one, ms_many, cpus_online, speedup / 100, speedup % 100);
    running = 0;
}

void workers_start() {
    if (running) return;
    running = 1;
    task_create("naczelnik", coordinator_thread, 0);
}
