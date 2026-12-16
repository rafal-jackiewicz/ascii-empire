// --- PLIK: src/taxes.c ---
// Zgubione Monety: pokaz wyścigu (race condition).
// Dwa wątki - poborcy - wrzucają po 10 milionów monet do wspólnego skarbca, po jednej.
// Na końcu w skarbcu powinno być dokładnie 20 milionów. Powinno.

#include "kprintf.h"
#include "timer.h"
#include "task.h"
#include "monitor.h"
#include "taxes.h"

static volatile unsigned int treasury;      // Wspólny skarbiec testowy
static volatile int collector_done[2];      // Który poborca już skończył
static volatile int test_running = 0;

#ifndef TAX_ONE_LINE
// Doliczenie jednej monety do stanu z księgi. Atrybut "noinline" zabrania kompilatorowi
// wklejenia tej funkcji w miejsce wywołania - chcemy, żeby to było prawdziwe wywołanie.
static unsigned int __attribute__((noinline)) add_coin(unsigned int balance) {
    return balance + 1;
}
#endif

// WĄTEK POBORCY
static void collector_thread(void* arg) {
    int me = (int)(unsigned int)arg;
    for (unsigned int i = 0; i < TAX_COINS; i++) {
#ifdef TAX_ONE_LINE
        // Wersja "jednolinijkowa" (make EXTRA=-DTAX_ONE_LINE). Wygląda na jedną operację,
        // ale procesor wykonuje ją w trzech krokach: wczytaj, dodaj, zapisz.
        treasury = treasury + 1;
#else
        // Te same trzy kroki rozpisane jawnie. Zegar może odebrać wątkowi procesor
        // po KAŻDYM z nich - także między odczytem a zapisem.
        unsigned int balance = treasury;        // 1. Poborca czyta stan skarbca z księgi
        balance = add_coin(balance);            // 2. Dolicza swoją monetę
        treasury = balance;                     // 3. Wpisuje nowy stan do księgi
#endif
    }
    collector_done[me] = 1;
}

// WĄTEK SKARBNIKA: rozsyła poborców, czeka na ich powrót i liczy pieniądze
static void treasurer_thread(void* arg) {
    (void)arg;
    treasury = 0;
    collector_done[0] = 0;
    collector_done[1] = 0;
    unsigned int start_tick = global_ticks;
    kprintf("[%u] Podatki: dwóch poborców rusza po %u monet każdy\n", global_ticks, TAX_COINS);

    task_create("poborca 1", collector_thread, (void*)0);
    task_create("poborca 2", collector_thread, (void*)1);

    // Czekamy, drzemiąc: co 20 ms sprawdzamy, czy obaj wrócili
    while (!collector_done[0] || !collector_done[1]) {
        sleep(2);
    }

    unsigned int expected = 2 * TAX_COINS;
    unsigned int lost = expected - treasury;
    kprintf("[%u] Podatki: zebrano %u monet, w skarbcu jest %u, ZGUBIONO %u (czas: %u ms)\n",
            global_ticks, expected, treasury, lost, (global_ticks - start_tick) * 10);
    if (lost == 0) {
        game_message("Podatki: zebrano %u monet, w skarbcu %u. Nic nie zginęło.", expected, treasury);
    } else {
        game_message("Podatki: zebrano %u monet, w skarbcu %u. ZGUBIONO %u!", expected, treasury, lost);
    }
    test_running = 0;
}

void taxes_start() {
    if (test_running) return;           // Poprzedni pobór jeszcze trwa
    test_running = 1;
    task_create("skarbnik", treasurer_thread, 0);
}
