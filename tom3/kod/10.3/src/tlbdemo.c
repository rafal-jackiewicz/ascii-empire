// --- PLIK: src/tlbdemo.c ---
// Pokaz "Plotka" (klawisz I): co się dzieje, gdy jeden procesor zmieni tablicę stron,
// a drugi się o tym nie dowie.
//   Plotkarz (procesor 0) podmienia ramkę pod pewnym adresem.
//   Słuchacz (procesor 1) czyta spod tego adresu przed podmianą i po niej.
// Tablica stron jest JEDNA, wspólna. Notesy TLB są DWA, osobne.

#include "kprintf.h"
#include "timer.h"
#include "task.h"
#include "irq.h"
#include "pmm.h"
#include "vmm.h"
#include "monitor.h"
#include "cpu.h"
#include "irqchip.h"
#include "smp.h"

#define GOSSIP_ADDRESS (DEMO_BASE + 0x50000000ul)         // Adres, pod którym nic dotąd nie mieszkało

static volatile int running = 0;
static volatile int step = 0;               // Kto ma teraz ruch (nieparzyste: słuchacz, parzyste: plotkarz)
static volatile unsigned int heard[4];      // Co słuchacz przeczytał w kolejnych krokach

// Słuchacz nie zasypia, tylko kręci się w pętli. Gdyby zasnął, jego procesor mógłby w tym
// czasie wykonać program użytkownika, a zmiana przestrzeni adresowej (zapis do CR3) czyści
// cały notes TLB - i nie byłoby czego pokazywać.
static void listener_thread(void* arg) {
    (void)arg;
    volatile unsigned int* address = (volatile unsigned int*)GOSSIP_ADDRESS;
    for (int i = 0; i < 4; i++) {
        while (step != 2 * i + 1) cpu_pause();
        heard[i] = *address;
        step = 2 * i + 2;
    }
}

// Czeka, aż słuchacz zrobi swój ruch; 0 = nie doczekaliśmy się
static int wait_for(int value) {
    for (int i = 0; i < 200 && step != value; i++) sleep(1);
    return step == value;
}

static void gossip_thread(void* arg) {
    (void)arg;
    uptr frame_a = pmm_alloc_frame(), frame_b = pmm_alloc_frame();
    if (frame_a == 0 || frame_b == 0) { running = 0; return; }
    *(unsigned int*)P2V(frame_a) = 1410;
    *(unsigned int*)P2V(frame_b) = 1791;
    volatile unsigned int* address = (volatile unsigned int*)GOSSIP_ADDRESS;

    kprintf("[%u] Plotka: adres %p, ramka A %p (liczba 1410), ramka B %p (liczba 1791)\n",
            global_ticks, (void*)GOSSIP_ADDRESS, (void*)frame_a, (void*)frame_b);
    vmm_map(GOSSIP_ADDRESS, frame_a, PAGE_WRITABLE);
    step = 0;
    Task* listener = task_create("słuchacz", listener_thread, 0);
    if (listener == 0) { running = 0; return; }
    task_set_cpu(listener, 1);

    int ok = 1;
    // 1. Obaj czytają ramkę A - słuchacz zapisuje sobie tłumaczenie w notesie procesora 1
    step = 1; ok &= wait_for(2);
    kprintf("      1. adres -> ramka A.            Procesor 0 czyta %u, procesor 1 czyta %u\n", *address, heard[0]);

    // 2. Podmiana po staremu: tablica stron + invlpg tylko u siebie
    vmm_remap_local_only(GOSSIP_ADDRESS, frame_b);
    unsigned int mine = *address;
    step = 3; ok &= wait_for(4);
    kprintf("      2. podmiana na B, invlpg tylko na procesorze 0.  Procesor 0 czyta %u, procesor 1 czyta %u%s\n",
            mine, heard[1], heard[1] == 1410 ? "  <- STARA RAMKA!" : "");

    // 3. Naprawa: goniec do pozostałych procesorów
    tlb_shootdown(GOSSIP_ADDRESS);
    step = 5; ok &= wait_for(6);
    kprintf("      3. goniec \"zapomnij adres\".     Procesor 0 czyta %u, procesor 1 czyta %u\n", *address, heard[2]);

    // 4. Od teraz vmm_map robi to samo: podmienia i od razu rozsyła gońców
    vmm_map(GOSSIP_ADDRESS, frame_a, PAGE_WRITABLE);
    mine = *address;
    step = 7; ok &= wait_for(8);
    kprintf("      4. vmm_map z powrotem na A.     Procesor 0 czyta %u, procesor 1 czyta %u\n", mine, heard[3]);

    vmm_unmap(GOSSIP_ADDRESS);
    pmm_free_frame(frame_a);
    pmm_free_frame(frame_b);

    int stale_seen = (heard[1] == 1410);
    int fixed = ok && heard[0] == 1410 && heard[2] == 1791 && heard[3] == 1410;
    kprintf("[%u] Plotka: %s; %s\n", global_ticks,
            stale_seen ? "procesor 1 czytał nieaktualną ramkę, dopóki nie dostał gońca"
                       : "tym razem notes procesora 1 zdążył się wyczyścić sam (spróbuj ponownie)",
            fixed ? "ZALICZONA" : "BŁĄD!");
    game_message("Plotka: procesor 1 po podmianie ramki czytał %u (procesor 0: 1791), po gońcu %u", heard[1], heard[2]);
    running = 0;
}

void tlb_demo_start() {
    if (running) return;
    if (!apic_mode || cpus_online < 2) {
        kprintf("[%u] Plotka: potrzebne są co najmniej dwa pracujące procesory (uruchom QEMU z -smp 2 lub więcej)\n", global_ticks);
        return;
    }
    running = 1;
    task_create("plotkarz", gossip_thread, 0);
}
