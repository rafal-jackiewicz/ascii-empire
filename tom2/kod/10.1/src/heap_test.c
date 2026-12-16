// --- PLIK: src/heap_test.c ---
// Test obciążeniowy sterty: milion operacji i pomiar fragmentacji.
// Ten sam, powtarzalny ciąg przydziałów i zwolnień puszczamy na dwóch alokatorach:
// starym (tom 1) i nowym. Wyniki trafiają do dziennika w postaci tabeli.

#include "io.h"
#include "kprintf.h"
#include "timer.h"
#include "pmm.h"
#include "vmm.h"
#include "heap.h"

#define SLOTS        256            // Tyle działek naraz może trzymać nasz "program"
#define COMPARE_OPS  100000         // Długość porównania stary - nowy
#define MILLION_OPS  1000000        // Długość próby wytrzymałości nowej sterty
#define OLD_ARENA_FRAMES 4096       // Stary alokator dostaje do zabawy 16 MB

// Generator liczb pseudolosowych "xorshift": trzy przesunięcia i trzy operacje XOR.
// Z tego samego ziarna zawsze powstaje ten sam ciąg - test jest powtarzalny.
static unsigned int random_state;
static unsigned int random_next() {
    random_state ^= random_state << 13;
    random_state ^= random_state >> 17;
    random_state ^= random_state << 5;
    return random_state;
}

// Rozmiary jak w życiu: dużo drobiazgów, trochę średnich, z rzadka coś wielkiego
static int random_size() {
    unsigned int dice = random_next() % 100;
    if (dice < 80) return 16 + random_next() % 240;          // 80%: 16-255 bajtów
    if (dice < 98) return 256 + random_next() % 3840;        // 18%: 256 B - 4 KB
    return 4096 + random_next() % 28672;                     //  2%: 4-32 KB
}

// Bilans testu: każdy przydział musi mieć swoje zwolnienie
static unsigned int total_allocs, total_frees;

// Jeden przebieg testu na wskazanym alokatorze.
// Co 'report_every' operacji woła funkcję 'report' (jeśli podano).
// Zwraca liczbę wykonanych operacji (mniej niż 'operations', gdy zabrakło pamięci).
static unsigned int run_workload(void* (*alloc)(int), void (*release)(void*),
                                 unsigned int operations, unsigned int report_every,
                                 void (*report)(unsigned int step, unsigned int live_bytes)) {
    static void* slot[SLOTS];
    static int slot_size[SLOTS];
    unsigned int live_bytes = 0;
    unsigned int done = 0;

    random_state = 2463534242u;     // Ziarno: zawsze to samo
    for (int i = 0; i < SLOTS; i++) slot[i] = 0;

    for (unsigned int step = 1; step <= operations; step++) {
        int i = random_next() % SLOTS;
        if (slot[i] != 0) {
            // Działka zajęta: zwalniamy ją
            release(slot[i]);
            total_frees++;
            live_bytes -= slot_size[i];
            slot[i] = 0;
        } else {
            // Działka pusta: przydzielamy nową o losowym rozmiarze
            int size = random_size();
            slot[i] = alloc(size);
            if (slot[i] == 0) break;            // Pamięć się skończyła
            total_allocs++;
            slot_size[i] = size;
            live_bytes += size;
        }
        done = step;
        if (report != 0 && step % report_every == 0) report(step, live_bytes);
    }

    // Sprzątanie: zwalniamy wszystko, co zostało
    for (int i = 0; i < SLOTS; i++) {
        if (slot[i] != 0) { release(slot[i]); total_frees++; }
    }
    return done;
}

// Wyniki starego alokatora zapamiętujemy, żeby wypisać je obok wyników nowego
#define SAMPLES 50
static unsigned int old_footprint[SAMPLES + 1];
static unsigned int reach_at_start;

static void report_old(unsigned int step, unsigned int live_bytes) {
    (void)live_bytes;
    old_footprint[step / (COMPARE_OPS / SAMPLES)] = old_heap_bytes();
}

static void report_new(unsigned int step, unsigned int live_bytes) {
    HeapStats stats;
    heap_get_stats(&stats);
    // Kolumny: operacja; bajty w użyciu; zasięg starej sterty; zasięg nowej; fragmentacja nowej.
    // "Zasięg" to odległość od początku sterty do końca ostatniej zajętej działki -
    // tyle pamięci alokator musiał dostać od systemu, żeby obsłużyć program.
    kprintf("DANE;%u;%u;%u;%u;%u\n", step, live_bytes / 1024,
            old_footprint[step / (COMPARE_OPS / SAMPLES)] / 1024,
            (stats.reach_bytes - reach_at_start) / 1024,
            heap_fragmentation(&stats));
}

// Mierzy średni koszt jednej operacji w cyklach procesora (przebieg "na sucho", bez raportów)
static unsigned int measure_cycles(void* (*alloc)(int), void (*release)(void*)) {
    unsigned long long start = read_cycle_counter();
    unsigned int done = run_workload(alloc, release, COMPARE_OPS, 0, 0);
    return (unsigned int)((read_cycle_counter() - start) / (done + 1));
}

void heap_stress_test() {
    HeapStats before, after;
    heap_get_stats(&before);
    reach_at_start = before.reach_bytes;
    total_allocs = 0;
    total_frees = 0;
    kprintf("[%u] Test sterty: %u operacji na starym i nowym alokatorze\n", global_ticks, COMPARE_OPS);

    // --- CZĘŚĆ 1: stary alokator na osobnym poletku 16 MB ---
    unsigned int arena = pmm_alloc_frames(OLD_ARENA_FRAMES);
    if (arena == 0) {
        kprintf("      (za mało pamięci RAM na poletko starego alokatora - pomijam porównanie)\n");
    } else {
        unsigned int arena_start = P2V(arena), arena_end = P2V(arena) + OLD_ARENA_FRAMES * PAGE_SIZE - 1;
        old_heap_init(arena_start, arena_end);
        unsigned int old_done = run_workload(old_malloc, old_free, COMPARE_OPS, COMPARE_OPS / SAMPLES, report_old);
        unsigned int old_final = old_heap_bytes();
        old_heap_init(arena_start, arena_end);                  // Czyste poletko do pomiaru czasu
        unsigned int old_cycles = measure_cycles(old_malloc, old_free);
        pmm_free_frames(arena, OLD_ARENA_FRAMES);
        kprintf("      stary alokator: %u operacji, zasięg sterty %u KB, średnio %u cykli na operację%s\n",
                old_done, old_final / 1024, old_cycles,
                old_done < COMPARE_OPS ? " - PAMIĘĆ SIĘ SKOŃCZYŁA!" : "");
    }

    // --- CZĘŚĆ 2: nowy alokator, ten sam ciąg operacji ---
    kprintf("DANE;operacja;w_uzyciu_KB;stara_sterta_KB;nowa_sterta_KB;fragmentacja_nowej_proc\n");
    unsigned int new_done = run_workload(malloc, free, COMPARE_OPS, COMPARE_OPS / SAMPLES, report_new);
    heap_get_stats(&after);
    unsigned int new_cycles = measure_cycles(malloc, free);
    kprintf("      nowy alokator:  %u operacji, sterta urosła o %u KB, średnio %u cykli na operację\n",
            new_done, (after.heap_bytes - before.heap_bytes) / 1024, new_cycles);

    // --- CZĘŚĆ 3: próba wytrzymałości - milion operacji na nowej stercie ---
    unsigned int start_tick = global_ticks;
    unsigned int million_done = run_workload(malloc, free, MILLION_OPS, 0, 0);
    heap_get_stats(&after);
    kprintf("      milion: %u operacji w %u ms\n", million_done, (global_ticks - start_tick) * 10);

    // Od kiedy w jądrze działa wiele wątków, sterta nie należy już tylko do testu:
    // w trakcie mógł powstać albo zakończyć się jakiś wątek, a z nim przybyć lub ubyć bloków.
    // Sprawdzamy więc to, za co test odpowiada sam: bilans przydziałów i zwolnień
    // oraz to, czy patrol nie znajdzie na stercie żadnej szkody.
    heap_check();
    int ok = (new_done == COMPARE_OPS && million_done == MILLION_OPS && total_allocs == total_frees);
    kprintf("      bilans: %u przydziałów, %u zwolnień\n", total_allocs, total_frees);
    kprintf("      przed testem: %u bloków zajętych, %u wolnych; po teście: %u zajętych, %u wolnych, fragmentacja %u%%\n",
            before.used_blocks, before.free_blocks, after.used_blocks, after.free_blocks, heap_fragmentation(&after));
    kprintf("[%u] Test sterty: %s\n", global_ticks, ok ? "ZALICZONY" : "BŁĄD!");
}
