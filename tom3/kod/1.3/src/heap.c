// --- PLIK: src/heap.c ---
// Geodeta po Awansie: sterta jądra, która dzieli duże bloki, scala sąsiednie wolne
// i sama dobiera sobie pamięć od zarządcy ramek.
// Od rozdziału 6.3 pilnują jej Strażnicy Miedzy: pieczęcie w nagłówkach, wartownik
// za każdą działką i farba, którą zamalowujemy pamięć świeżą i zwolnioną.

#include "kprintf.h"
#include "panic.h"
#include "pmm.h"
#include "vmm.h"
#include "sync.h"
#include "heap.h"

// Tabliczka Geodety (nagłówek bloku): 24 bajty przed każdą działką.
// Bloki tworzą listę dwukierunkową ułożoną w kolejności adresów - sąsiad na liście
// to zarazem sąsiad w pamięci. Dzięki temu scalanie jest banalnie proste.
typedef struct Block {
    unsigned int seal;          // Pieczęć: BLOCK_USED albo BLOCK_FREE. Cokolwiek innego = nagłówek zniszczony
    unsigned int size;          // Rozmiar działki w bajtach (bez tabliczki), zawsze wielokrotność 8
    unsigned int requested;     // O ile bajtów NAPRAWDĘ poproszono (tuż za nimi stoi wartownik)
    unsigned int caller;        // Adres w kodzie, spod którego wywołano malloc (potem: free)
    struct Block* prev;         // Poprzedni blok (niższy adres); 0 = to pierwszy blok
    struct Block* next;         // Następny blok (wyższy adres); 0 = to ostatni blok
} Block;

#define BLOCK_USED   0xB10C0A11u    // "blok zajęty"
#define BLOCK_FREE   0xF4EEB10Cu    // "blok wolny"
#define SENTINEL     0xDEADBEEFu    // Wartownik: 4 bajty tuż za danymi programu
#define PAINT_NEW    0xCD           // Farba na świeżo przydzieloną pamięć ("czysta, ale nieustawiona")
#define PAINT_DEAD   0xDD           // Farba na pamięć zwolnioną ("martwa")

#define MIN_SPLIT   16          // Nie odcinamy resztek mniejszych niż 16 bajtów
#define GROW_BYTES  (256 * 1024) // Stertę powiększamy porcjami co najmniej 256 KB

static Spinlock heap_lock = SPINLOCK_INIT;     // Pilnuje listy bloków
static Block* first_block = 0;
static Block* last_block = 0;
static unsigned int heap_top = HEAP_BASE;      // Pierwszy adres ZA stertą

// Dobiera pamięć: prosi zarządcę ramek o kolejne ramki i podpina je na końcu sterty.
// Ramki mogą pochodzić z zupełnie różnych miejsc RAM-u - dzięki stronicowaniu
// sterta i tak widzi je jako jeden ciągły obszar adresów.
static int heap_grow(unsigned int bytes) {
    unsigned int pages = (bytes + PAGE_SIZE - 1) / PAGE_SIZE;
    if (heap_top + pages * PAGE_SIZE > HEAP_BASE + HEAP_MAX_BYTES) return 0;   // Koniec przydzielonych adresów

    unsigned int old_top = heap_top;
    for (unsigned int i = 0; i < pages; i++) {
        unsigned int frame = pmm_alloc_frame();
        if (frame == 0 || !vmm_map(heap_top, frame, PAGE_WRITABLE)) {
            if (frame != 0) pmm_free_frame(frame);
            // Zabrakło pamięci w połowie: oddajemy to, co już wzięliśmy
            while (heap_top > old_top) {
                unsigned int physical;
                heap_top -= PAGE_SIZE;
                vmm_translate(heap_top, &physical);
                vmm_unmap(heap_top);
                pmm_free_frame(physical);
            }
            return 0;
        }
        heap_top += PAGE_SIZE;
    }

    // Nowy obszar staje się wolnym blokiem na końcu listy...
    Block* block = (Block*)old_top;
    block->seal = BLOCK_FREE;
    block->size = pages * PAGE_SIZE - sizeof(Block);
    block->requested = 0;
    block->caller = 0;
    block->prev = last_block;
    block->next = 0;
    if (last_block != 0) last_block->next = block; else first_block = block;
    last_block = block;

    // ...a jeśli poprzedni ostatni blok też był wolny, od razu je scalamy
    if (block->prev != 0 && block->prev->seal == BLOCK_FREE) {
        Block* left = block->prev;
        left->size += sizeof(Block) + block->size;
        left->next = 0;
        last_block = left;
    }
    return 1;
}

void init_heap() {
    first_block = 0;
    last_block = 0;
    heap_top = HEAP_BASE;
    if (!heap_grow(GROW_BYTES)) panic("Za mało pamięci RAM na stertę jądra");
}

// Zamalowuje obszar pamięci jednym bajtem
static void paint(void* start, unsigned int bytes, unsigned char color) {
    unsigned char* p = (unsigned char*)start;
    for (unsigned int i = 0; i < bytes; i++) p[i] = color;
}

// Wartownik stoi tuż za ostatnim bajtem, o który poproszono. Adres może nie być
// wyrównany do 4 bajtów, więc czytamy i piszemy go bajt po bajcie.
static void sentinel_post(Block* block) {
    unsigned char* p = (unsigned char*)(block + 1) + block->requested;
    for (int i = 0; i < 4; i++) p[i] = (unsigned char)(SENTINEL >> (8 * i));
}

static int sentinel_alive(Block* block) {
    unsigned char* p = (unsigned char*)(block + 1) + block->requested;
    for (int i = 0; i < 4; i++) {
        if (p[i] != (unsigned char)(SENTINEL >> (8 * i))) return 0;
    }
    return 1;
}

// Właściwy przydział. Wołany wyłącznie z malloc(), pod blokadą sterty.
static void* heap_alloc(int size, unsigned int caller) {
    if (size <= 0) return 0;
    // Do prośby doliczamy 4 bajty na wartownika i zaokrąglamy w górę do 8 bajtów
    unsigned int wanted = ((unsigned int)size + 4 + 7) & ~7u;
    if (wanted < (unsigned int)size) return 0;                  // Licznik się przekręcił

    for (int attempt = 0; attempt < 2; attempt++) {
        // Pierwszy pasujący (first fit): idziemy od początku i bierzemy pierwszy
        // wolny blok, który jest wystarczająco duży.
        for (Block* block = first_block; block != 0; block = block->next) {
            if (block->seal != BLOCK_FREE || block->size < wanted) continue;

            // DZIELENIE: jeśli blok jest wyraźnie za duży, odcinamy nadmiar jako nowy wolny blok.
            if (block->size >= wanted + sizeof(Block) + MIN_SPLIT) {
                Block* rest = (Block*)((char*)block + sizeof(Block) + wanted);
                rest->seal = BLOCK_FREE;
                rest->size = block->size - wanted - sizeof(Block);
                rest->requested = 0;
                rest->caller = 0;
                rest->prev = block;
                rest->next = block->next;
                if (block->next != 0) block->next->prev = rest; else last_block = rest;
                block->next = rest;
                block->size = wanted;
            }

            block->seal = BLOCK_USED;
            block->requested = (unsigned int)size;
            block->caller = caller;
            if (MEMORY_GUARDS) paint(block + 1, block->size, PAINT_NEW);
            sentinel_post(block);
            return (void*)(block + 1);
        }

        // Nic nie pasuje: dobieramy pamięć i próbujemy jeszcze raz
        unsigned int grow = wanted + sizeof(Block);
        if (grow < GROW_BYTES) grow = GROW_BYTES;
        if (!heap_grow(grow)) return 0;
    }
    return 0;
}

// Właściwe zwolnienie. Wołane wyłącznie z free(), pod blokadą sterty.
static void heap_release(void* ptr, unsigned int caller) {
    Block* block = (Block*)ptr - 1;

    // --- KONTROLA GRANICZNA: zanim cokolwiek zwolnimy, sprawdzamy dokumenty ---
    if ((unsigned int)block < HEAP_BASE || (unsigned int)ptr >= heap_top) {
        panicf("free(%p): ten adres w ogóle nie leży na stercie", ptr);
    }
    if (block->seal == BLOCK_FREE) {
        panicf("Podwójne zwolnienie: blok %p (%u B) zwolniono już wcześniej w %p", ptr, block->requested, block->caller);
    }
    if (block->seal != BLOCK_USED) {
        panicf("free(%p): to nie jest początek przydzielonego bloku (zły wskaźnik albo zniszczony nagłówek)", ptr);
    }
    if (!sentinel_alive(block)) {
        panicf("Przepełnienie bufora: zapisano ZA końcem bloku %p (%u B) przydzielonego w %p", ptr, block->requested, block->caller);
    }

    block->seal = BLOCK_FREE;
    block->caller = caller;                 // Zapamiętujemy, kto zwolnił
    if (MEMORY_GUARDS) paint(ptr, block->size, PAINT_DEAD);     // Kto użyje tej pamięci po zwolnieniu, zobaczy same 0xDD

    // SCALANIE z prawym sąsiadem: jeśli też jest wolny, wchłaniamy go razem z jego tabliczką
    Block* right = block->next;
    if (right != 0 && right->seal == BLOCK_FREE) {
        block->size += sizeof(Block) + right->size;
        block->next = right->next;
        if (right->next != 0) right->next->prev = block; else last_block = block;
    }

    // SCALANIE z lewym sąsiadem: teraz to on wchłania nas
    Block* left = block->prev;
    if (left != 0 && left->seal == BLOCK_FREE) {
        left->size += sizeof(Block) + block->size;
        left->next = block->next;
        if (block->next != 0) block->next->prev = left; else last_block = left;
    }
}

// STERTA DLA WIELU WĄTKÓW
// Dzielenie i scalanie bloków to kilkanaście powiązanych zapisów. Gdyby zegar wywłaszczył
// wątek w połowie, a następny wątek też zawołał malloc, zastałby listę bloków w stanie
// "w trakcie remontu". Dlatego każdą operację wykonujemy pod blokadą sterty.
void* malloc(int size) {
    // Kto prosi o pamięć? Kompilator potrafi podać adres, pod który wróci ta funkcja.
    unsigned int caller = (unsigned int)__builtin_return_address(0);
    spin_lock(&heap_lock);
    void* result = heap_alloc(size, caller);
    spin_unlock(&heap_lock);
    return result;
}

void free(void* ptr) {
    if (ptr == 0) return;
    unsigned int caller = (unsigned int)__builtin_return_address(0);
    spin_lock(&heap_lock);
    heap_release(ptr, caller);
    spin_unlock(&heap_lock);
}

// PATROL: obchodzi całą stertę i sprawdza każdą tabliczkę, każde ogniwo listy i każdego
// wartownika. Wykrywa szkody także w blokach, których nikt jeszcze nie zwolnił.
void heap_check() {
    spin_lock(&heap_lock);
    for (Block* block = first_block; block != 0; block = block->next) {
        if (block->seal != BLOCK_USED && block->seal != BLOCK_FREE) {
            panicf("Patrol sterty: zniszczony nagłówek bloku pod adresem %p", block);
        }
        if (block->next != 0 && block->next->prev != block) {
            panicf("Patrol sterty: zerwany łańcuch bloków za adresem %p", block);
        }
        if (block->seal == BLOCK_USED && !sentinel_alive(block)) {
            panicf("Patrol sterty: przepełnienie bufora w bloku %p (%u B) przydzielonym w %p",
                   block + 1, block->requested, block->caller);
        }
    }
    spin_unlock(&heap_lock);
}

void heap_get_stats(HeapStats* stats) {
    spin_lock(&heap_lock);
    stats->heap_bytes = heap_top - HEAP_BASE;
    stats->used_bytes = 0;
    stats->free_bytes = 0;
    stats->largest_free = 0;
    stats->used_blocks = 0;
    stats->free_blocks = 0;
    stats->reach_bytes = 0;

    for (Block* block = first_block; block != 0; block = block->next) {
        if (block->seal == BLOCK_FREE) {
            stats->free_blocks++;
            stats->free_bytes += block->size;
            if (block->size > stats->largest_free) stats->largest_free = block->size;
        } else {
            stats->used_blocks++;
            stats->used_bytes += block->size;
            stats->reach_bytes = (unsigned int)block + sizeof(Block) + block->size - HEAP_BASE;
        }
    }
    spin_unlock(&heap_lock);
}

unsigned int heap_fragmentation(const HeapStats* stats) {
    if (stats->free_bytes == 0) return 0;
    // Mianownik dzielimy przez 100, zamiast mnożyć licznik (przekręciłby się); "+ 1" chroni przed dzieleniem przez zero
    return 100 - stats->largest_free / (stats->free_bytes / 100 + 1);
}
