// --- PLIK: src/economy.c ---
// Kopalnia i mennica: klasyczny układ "producent - konsument".
// Kopalnia wydobywa bryłę rudy co sekundę i odkłada ją do magazynu. Mennica zabiera bryłę
// z magazynu i przez dwie i pół sekundy bije z niej monety. Magazyn mieści cztery bryły.
//
// Dwa pytania, na które odpowiadają semafory:
//   - co ma zrobić mennica, gdy magazyn jest PUSTY?   (zasnąć, aż coś się pojawi)
//   - co ma zrobić kopalnia, gdy magazyn jest PEŁNY?  (zasnąć, aż zwolni się miejsce)

#include "kprintf.h"
#include "timer.h"
#include "task.h"
#include "sync.h"
#include "game.h"
#include "economy.h"

static int store[STORE_CAPACITY];       // Magazyn: kolejka kołowa numerów brył
static int store_head = 0;              // Skąd mennica zabiera
static int store_tail = 0;              // Dokąd kopalnia odkłada
static volatile int store_count = 0;    // Ile brył leży w magazynie (do wyświetlania)

static Semaphore free_places;           // Licznik WOLNYCH miejsc w magazynie (na starcie 4)
static Semaphore ore_ready;             // Licznik brył gotowych do zabrania (na starcie 0)
static Mutex store_mutex;               // Pilnuje samej tablicy i jej wskaźników

// WĄTEK KOPALNI (producent)
static void mine_thread(void* arg) {
    (void)arg;
    int ore_number = 0;
    while (1) {
        sleep(100);                     // Wydobycie jednej bryły trwa sekundę
        ore_number++;

        sem_down(&free_places);         // Rezerwujemy miejsce; jeśli magazyn pełny - śpimy tutaj

        mutex_lock(&store_mutex);       // Krótka sekcja krytyczna: sama tablica
        store[store_tail] = ore_number;
        store_tail = (store_tail + 1) % STORE_CAPACITY;
        store_count++;
        mutex_unlock(&store_mutex);

        sem_up(&ore_ready);             // Ogłaszamy: jest o jedną bryłę więcej (budzi mennicę)
    }
}

// WĄTEK MENNICY (konsument)
static void mint_thread(void* arg) {
    (void)arg;
    while (1) {
        sem_down(&ore_ready);           // Czekamy na bryłę; jeśli magazyn pusty - śpimy tutaj

        mutex_lock(&store_mutex);
        int ore_number = store[store_head];
        store_head = (store_head + 1) % STORE_CAPACITY;
        store_count--;
        mutex_unlock(&store_mutex);

        sem_up(&free_places);           // Ogłaszamy: zwolniło się miejsce (budzi kopalnię)

        sleep(250);                     // Bicie monet trwa dwie i pół sekundy
        gold_add(5);                    // Pięć złotych monet do prawdziwego skarbca
        if (ore_number % 10 == 0) {
            kprintf("[%u] Mennica: przetopiono bryłę nr %d, w magazynie czeka %d\n",
                    global_ticks, ore_number, store_count);
        }
    }
}

void economy_start() {
    sem_init(&free_places, STORE_CAPACITY);
    sem_init(&ore_ready, 0);
    mutex_init(&store_mutex, "magazyn");
    task_create("kopalnia", mine_thread, 0);
    task_create("mennica", mint_thread, 0);
}

int economy_ore_in_store() { return store_count; }
