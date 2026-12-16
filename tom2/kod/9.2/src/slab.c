// --- PLIK: src/slab.c ---
// Koszary: alokator płytowy (slab).
// Pomysł: skoro wszystkie obiekty mają TEN SAM rozmiar, to nie trzeba niczego szukać,
// dzielić ani scalać. Bierzemy całą ramkę 4 KB ("płytę"), kroimy ją na równe prycze
// i łączymy wolne prycze w łańcuszek. Przydział = zdjęcie pierwszej pryczy z łańcuszka.

#include "io.h"
#include "kprintf.h"
#include "panic.h"
#include "timer.h"
#include "pmm.h"
#include "vmm.h"
#include "heap.h"
#include "sync.h"
#include "slab.h"

// Nagłówek płyty: leży na samym początku ramki, za nim ciągną się prycze
typedef struct Slab {
    SlabCache* cache;           // Do których koszar należy płyta
    struct Slab* prev;          // Sąsiednie płyty na liście
    struct Slab* next;
    void* free_list;            // Pierwsza wolna prycza (0 = płyta pełna)
    unsigned int used;          // Ile prycz jest zajętych
} Slab;

struct SlabCache {
    const char* name;
    unsigned int object_size;   // Rozmiar jednej pryczy
    unsigned int per_slab;      // Ile prycz mieści jedna płyta
    Slab* partial;              // Płyty, na których są jeszcze wolne prycze
    Slab* full;                 // Płyty zajęte w całości
    unsigned int slabs;         // Liczba płyt
    unsigned int used;          // Liczba zajętych prycz we wszystkich płytach
};

#define MAX_CACHES 8
static Spinlock slab_lock = SPINLOCK_INIT;     // Jedna blokada dla wszystkich koszar
static SlabCache caches[MAX_CACHES];
static int cache_count = 0;

SlabCache* slab_cache_create(const char* name, unsigned int object_size) {
    if (cache_count == MAX_CACHES) panic("slab: za dużo koszar");

    // Wolna prycza przechowuje w sobie wskaźnik na następną wolną, więc musi mieć
    // co najmniej 4 bajty. Rozmiar zaokrąglamy w górę do wielokrotności 4.
    if (object_size < sizeof(void*)) object_size = sizeof(void*);
    object_size = (object_size + 3) & ~3u;
    if (object_size > PAGE_SIZE - sizeof(Slab)) panic("slab: obiekt nie mieści się na płycie");

    SlabCache* cache = &caches[cache_count++];
    cache->name = name;
    cache->object_size = object_size;
    cache->per_slab = (PAGE_SIZE - sizeof(Slab)) / object_size;
    cache->partial = 0;
    cache->full = 0;
    cache->slabs = 0;
    cache->used = 0;
    return cache;
}

// --- Operacje na listach płyt ---
static void list_remove(Slab** list, Slab* slab) {
    if (slab->prev != 0) slab->prev->next = slab->next; else *list = slab->next;
    if (slab->next != 0) slab->next->prev = slab->prev;
}

static void list_add(Slab** list, Slab* slab) {
    slab->prev = 0;
    slab->next = *list;
    if (*list != 0) (*list)->prev = slab;
    *list = slab;
}

// Nowa płyta: jedna ramka od zarządcy, pokrojona na prycze
static Slab* slab_create(SlabCache* cache) {
    unsigned int frame = pmm_alloc_frame();
    if (frame == 0) return 0;

    Slab* slab = (Slab*)P2V(frame);
    slab->cache = cache;
    slab->used = 0;
    slab->free_list = 0;

    // Łańcuszek wolnych prycz: w pierwszych 4 bajtach każdej zapisujemy adres następnej.
    // Idziemy od końca, żeby na czele łańcuszka znalazła się prycza o najniższym adresie.
    char* first = (char*)(slab + 1);
    for (int i = (int)cache->per_slab - 1; i >= 0; i--) {
        void** bunk = (void**)(first + i * cache->object_size);
        *bunk = slab->free_list;
        slab->free_list = bunk;
    }
    cache->slabs++;
    return slab;
}

void* slab_alloc(SlabCache* cache) {
    spin_lock(&slab_lock);
    Slab* slab = cache->partial;
    if (slab == 0) {
        slab = slab_create(cache);
        if (slab == 0) {
            spin_unlock(&slab_lock);
            return 0;
        }
        list_add(&cache->partial, slab);
    }

    // Cały przydział to te trzy linie: zdejmujemy pierwszą pryczę z łańcuszka
    void** bunk = (void**)slab->free_list;
    slab->free_list = *bunk;
    slab->used++;
    cache->used++;

    // Płyta się zapełniła: przenosimy ją na listę pełnych, żeby nie zaglądać do niej na próżno
    if (slab->free_list == 0) {
        list_remove(&cache->partial, slab);
        list_add(&cache->full, slab);
    }
    spin_unlock(&slab_lock);
    return bunk;
}

void slab_free(SlabCache* cache, void* object) {
    if (object == 0) return;
    spin_lock(&slab_lock);

    // Skąd wiemy, na której płycie leży obiekt? Płyta to cała ramka 4 KB, a jej nagłówek
    // leży na początku ramki - wystarczy wyzerować dolne 12 bitów adresu obiektu!
    Slab* slab = (Slab*)((unsigned int)object & 0xFFFFF000);
    if (slab->cache != cache) panic("slab_free: ten obiekt nie pochodzi z tych koszar");

    // Strażnik koszar: czy ta prycza nie leży już w łańcuszku wolnych?
    // Przejście po łańcuszku jednej płyty to najwyżej kilkaset kroków.
    for (void** bunk = (void**)slab->free_list; MEMORY_GUARDS && bunk != 0; bunk = (void**)*bunk) {
        if (bunk == (void**)object) {
            panicf("Podwójne zwolnienie w koszarach \"%s\": obiekt %p jest już wolny", cache->name, object);
        }
    }

    int was_full = (slab->free_list == 0);

    // Prycza wraca na czoło łańcuszka
    void** bunk = (void**)object;
    *bunk = slab->free_list;
    slab->free_list = bunk;
    slab->used--;
    cache->used--;

    if (was_full) {
        list_remove(&cache->full, slab);
        list_add(&cache->partial, slab);
    }

    // Płyta opustoszała. Jeśli koszary mają inne płyty z wolnymi pryczami, tę oddajemy
    // zarządcy ramek; ostatnią zostawiamy, żeby przy następnym przydziale nie zaczynać od zera.
    if (slab->used == 0 && (slab->prev != 0 || slab->next != 0)) {
        list_remove(&cache->partial, slab);
        cache->slabs--;
        pmm_free_frame(V2P(slab));
    }
    spin_unlock(&slab_lock);
}

unsigned int slab_used_objects(SlabCache* cache) { return cache->used; }
unsigned int slab_page_count(SlabCache* cache)   { return cache->slabs; }

void slab_report() {
    for (int i = 0; i < cache_count; i++) {
        SlabCache* cache = &caches[i];
        kprintf("      koszary \"%s\": obiekt %u B, %u na płytę, płyt %u (%u KB), zajętych prycz %u z %u\n",
                cache->name, cache->object_size, cache->per_slab, cache->slabs, cache->slabs * 4,
                cache->used, cache->slabs * cache->per_slab);
    }
}

// WYŚCIG: koszary kontra malloc.
// Zadanie: 200 razy z rzędu przydziel 500 obiektów po 24 bajty i zwolnij je wszystkie.
#define RACE_OBJECTS 500
#define RACE_ROUNDS  200

void slab_benchmark() {
    static void* object[RACE_OBJECTS];
    SlabCache* cache = slab_cache_create("wyścig", 24);
    unsigned int operations = RACE_OBJECTS * RACE_ROUNDS * 2;

    unsigned long long start = read_cycle_counter();
    for (int round = 0; round < RACE_ROUNDS; round++) {
        for (int i = 0; i < RACE_OBJECTS; i++) object[i] = malloc(24);
        for (int i = 0; i < RACE_OBJECTS; i++) free(object[i]);
    }
    unsigned int malloc_cycles = (unsigned int)((read_cycle_counter() - start) / operations);

    start = read_cycle_counter();
    for (int round = 0; round < RACE_ROUNDS; round++) {
        for (int i = 0; i < RACE_OBJECTS; i++) object[i] = slab_alloc(cache);
        for (int i = 0; i < RACE_OBJECTS; i++) slab_free(cache, object[i]);
    }
    unsigned int slab_cycles = (unsigned int)((read_cycle_counter() - start) / operations);

    kprintf("Wyścig alokatorów (%u operacji na obiektach 24 B): malloc %u cykli na operację, koszary %u cykli na operację\n",
            operations, malloc_cycles, slab_cycles);
    cache_count--;      // Koszary "wyścig" były tylko na chwilę (ich jedyna płyta jest pusta)
    pmm_free_frame(V2P(cache->partial));
}
