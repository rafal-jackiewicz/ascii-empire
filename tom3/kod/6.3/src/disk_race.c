// --- PLIK: src/disk_race.c ---
// Wyścig Magazynierów (klawisz F6): ile trwa przeczytanie megabajta z dysku różnymi sposobami?
// Czytamy sektory wprost z urządzenia, z pominięciem systemu plików i pamięci podręcznej.

#include "kprintf.h"
#include "io.h"
#include "timer.h"
#include "task.h"
#include "pmm.h"
#include "vmm.h"
#include "block.h"
#include "ata.h"
#include "ahci.h"

#define RACE_SECTORS 2048           // 2048 sektorów = 1 MB

static volatile int race_running = 0;

// Suma kontrolna: wszystkie sposoby muszą przeczytać DOKŁADNIE to samo
static unsigned int checksum_add(unsigned int sum, const unsigned char* data, unsigned int length) {
    for (unsigned int i = 0; i < length; i++) sum = sum * 31 + data[i];
    return sum;
}

static void print_result(const char* name, unsigned int ms, unsigned int checksum, unsigned int interrupts, unsigned int ticks) {
    if (ms == 0) ms = 1;
    kprintf("      %-34s %5u ms  %6u KB/s  przerwań dysku: %4u  suma %p\n",
            name, ms, RACE_SECTORS / 2 * 1000 / ms, interrupts, checksum);
    (void)ticks;
}

// Bieg sektor po sektorze przez interfejs urządzenia blokowego
static int run_single(BlockDevice* device, const char* name) {
    static unsigned char sector[BLOCK_SIZE];
    unsigned int checksum = 0;
    unsigned int interrupts_before = ahci_interrupt_count;
    unsigned long long start = read_cycle_counter();
    for (unsigned int lba = 0; lba < RACE_SECTORS; lba++) {
        if (!device->read(lba, sector)) { kprintf("      %s: BŁĄD odczytu sektora %u\n", name, lba); return 0; }
        checksum = checksum_add(checksum, sector, BLOCK_SIZE);
    }
    print_result(name, stopwatch_ms(start), checksum, ahci_interrupt_count - interrupts_before, 0);
    return 1;
}

// Bieg dużymi krokami: jedno polecenie = 128 sektorów (64 KB) prosto do pamięci
static int run_many() {
    unsigned int frames = AHCI_MAX_SECTORS * BLOCK_SIZE / PAGE_SIZE;        // 16 ramek leżących obok siebie
    unsigned int physical = pmm_alloc_frames(frames);
    if (physical == 0) { kprintf("      brak 64 KB ciągłej pamięci\n"); return 0; }
    unsigned char* data = (unsigned char*)P2V(physical);

    unsigned int checksum = 0;
    unsigned int interrupts_before = ahci_interrupt_count;
    unsigned long long start = read_cycle_counter();
    int ok = 1;
    for (unsigned int lba = 0; lba < RACE_SECTORS && ok; lba += AHCI_MAX_SECTORS) {
        ok = ahci_transfer(lba, AHCI_MAX_SECTORS, physical, 0);
        if (ok) checksum = checksum_add(checksum, data, AHCI_MAX_SECTORS * BLOCK_SIZE);
    }
    if (ok) print_result("AHCI, DMA, po 128 sektorów", stopwatch_ms(start), checksum, ahci_interrupt_count - interrupts_before, 0);
    else kprintf("      AHCI po 128 sektorów: BŁĄD\n");
    pmm_free_frames(physical, frames);
    return ok;
}

static void race_thread(void* arg) {
    (void)arg;
    kprintf("[%u] Wyścig Magazynierów: odczyt %u sektorów (1 MB)\n", global_ticks, RACE_SECTORS);

    if (dysk_gotowy) run_single(&ata_device, "ATA, PIO, po 1 sektorze");
    if (ahci_disk_ready) {
        ahci_use_interrupts = 0;
        run_single(&ahci_device, "AHCI, DMA, odpytywanie, po 1");
        ahci_use_interrupts = 1;
        run_single(&ahci_device, "AHCI, DMA, przerwania, po 1");
        run_many();
    }
    kprintf("[%u] Wyścig Magazynierów: meta\n", global_ticks);
    race_running = 0;
}

void disk_race_start() {
    if (race_running) return;
    race_running = 1;
    task_create("wyścig dysków", race_thread, 0);
}
