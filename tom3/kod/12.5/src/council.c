// --- PLIK: src/council.c ---
// Narada strategów (klawisz E): ten sam pomiar co "rachmistrze" z rozdziału 2.2, ale tym razem
// pracują PROGRAMY UŻYTKOWNIKA - z własnymi przestrzeniami adresowymi, wywołaniami systemowymi
// i przełączaniem między pierścieniem 3 a 0. Runda pierwsza: wszyscy na procesorze 0.
// Runda druga: każdy tam, gdzie znajdzie wolny procesor.

#include "kprintf.h"
#include "timer.h"
#include "task.h"
#include "process.h"
#include "hpet.h"
#include "monitor.h"
#include "cpu.h"
#include "smp.h"

#define STRATEGISTS 4

static volatile int running = 0;

static unsigned int run_round(int spread, int* finished) {
    int saved = smp_spread;
    smp_spread = spread;                    // process_spawn patrzy na ten przełącznik
    unsigned long long start_ns = hpet_now_ns();
    unsigned int start_tick = global_ticks;

    unsigned int pids[STRATEGISTS];
    for (int i = 0; i < STRATEGISTS; i++) pids[i] = process_spawn("strateg", PARENT_KERNEL);
    smp_spread = saved;

    *finished = 0;
    for (int i = 0; i < STRATEGISTS; i++) {
        if (pids[i] != 0 && process_wait(pids[i], PARENT_KERNEL) >= 0) (*finished)++;
    }
    if (hpet_present) return (unsigned int)((hpet_now_ns() - start_ns) / 1000000);
    return (global_ticks - start_tick) * 10;
}

static void council_thread(void* arg) {
    (void)arg;
    int done_a, done_b;
    unsigned int kicks_before = ipi_resched_count;
    kprintf("[%u] Narada: %d strategów (programy użytkownika), pracujących procesorów: %u\n", global_ticks, STRATEGISTS, cpus_online);

    unsigned int ms_one = run_round(0, &done_a);
    kprintf("      wszyscy na procesorze 0:    %5u ms, skończyło %d\n", ms_one, done_a);
    unsigned int ms_many = run_round(1, &done_b);
    kprintf("      na dowolnych procesorach:   %5u ms, skończyło %d\n", ms_many, done_b);

    if (ms_many == 0) ms_many = 1;
    unsigned int speedup = ms_one * 100 / ms_many;
    kprintf("[%u] Narada: przyspieszenie %u.%02u raza; gońców \"obudź się\" w tym czasie: %u; %s\n", global_ticks,
            speedup / 100, speedup % 100, ipi_resched_count - kicks_before,
            (done_a == STRATEGISTS && done_b == STRATEGISTS) ? "ZALICZONA" : "BŁĄD!");
    game_message("Narada strategów: %u ms na jednym procesorze, %u ms na %u - przyspieszenie %u.%02u raza",
                 ms_one, ms_many, cpus_online, speedup / 100, speedup % 100);
    running = 0;
}

void council_start() {
    if (running) return;
    running = 1;
    task_create("marszałek", council_thread, 0);
}
