// --- PLIK: src/heap.c ---
// Geodeta po Awansie: sterta jądra, która dzieli duże bloki, scala sąsiednie wolne
// i sama dobiera sobie pamięć od zarządcy ramek.

#include "kprintf.h"
#include "panic.h"
#include "pmm.h"
#include "vmm.h"
#include "heap.h"

// Tabliczka Geodety (nagłówek bloku): 16 bajtów przed każdą działką.
// Bloki tworzą listę dwukierunkową ułożoną w kolejności adresów - sąsiad na liście
// to zarazem sąsiad w pamięci. Dzięki temu scalanie jest banalnie proste.
typedef struct Block {
    unsigned int size;          // Rozmiar działki w bajtach (bez tabliczki), zawsze wielokrotność 8
    int is_free;                // 1 = wolna, 0 = zajęta
    struct Block* prev;         // Poprzedni blok (niższy adres); 0 = to pierwszy blok
    struct Block* next;         // Następny blok (wyższy adres); 0 = to ostatni blok
} Block;

#define MIN_SPLIT   16          // Nie odcinamy resztek mniejszych niż 16 bajtów
#define GROW_BYTES  (256 * 1024) // Stertę powiększamy porcjami co najmniej 256 KB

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
    block->size = pages * PAGE_SIZE - sizeof(Block);
    block->is_free = 1;
    block->prev = last_block;
    block->next = 0;
    if (last_block != 0) last_block->next = block; else first_block = block;
    last_block = block;

    // ...a jeśli poprzedni ostatni blok też był wolny, od razu je scalamy
    if (block->prev != 0 && block->prev->is_free) {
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

void* malloc(int size) {
    if (size <= 0) return 0;
    unsigned int wanted = ((unsigned int)size + 7) & ~7u;       // Zaokrąglenie w górę do 8 bajtów
    if (wanted < (unsigned int)size) return 0;                  // Licznik się przekręcił

    for (int attempt = 0; attempt < 2; attempt++) {
        // Pierwszy pasujący (first fit): idziemy od początku i bierzemy pierwszy
        // wolny blok, który jest wystarczająco duży.
        for (Block* block = first_block; block != 0; block = block->next) {
            if (!block->is_free || block->size < wanted) continue;

            // DZIELENIE: jeśli blok jest wyraźnie za duży, odcinamy nadmiar jako nowy wolny blok.
            // (Stary Geodeta oddawał całą działkę, nawet gdy proszono o jej setną część.)
            if (block->size >= wanted + sizeof(Block) + MIN_SPLIT) {
                Block* rest = (Block*)((char*)block + sizeof(Block) + wanted);
                rest->size = block->size - wanted - sizeof(Block);
                rest->is_free = 1;
                rest->prev = block;
                rest->next = block->next;
                if (block->next != 0) block->next->prev = rest; else last_block = rest;
                block->next = rest;
                block->size = wanted;
            }

            block->is_free = 0;
            return (void*)(block + 1);
        }

        // Nic nie pasuje: dobieramy pamięć i próbujemy jeszcze raz
        unsigned int grow = wanted + sizeof(Block);
        if (grow < GROW_BYTES) grow = GROW_BYTES;
        if (!heap_grow(grow)) return 0;
    }
    return 0;
}

void free(void* ptr) {
    if (ptr == 0) return;
    Block* block = (Block*)ptr - 1;
    block->is_free = 1;

    // SCALANIE z prawym sąsiadem: jeśli też jest wolny, wchłaniamy go razem z jego tabliczką
    Block* right = block->next;
    if (right != 0 && right->is_free) {
        block->size += sizeof(Block) + right->size;
        block->next = right->next;
        if (right->next != 0) right->next->prev = block; else last_block = block;
    }

    // SCALANIE z lewym sąsiadem: teraz to on wchłania nas
    Block* left = block->prev;
    if (left != 0 && left->is_free) {
        left->size += sizeof(Block) + block->size;
        left->next = block->next;
        if (block->next != 0) block->next->prev = left; else last_block = left;
    }
}

void heap_get_stats(HeapStats* stats) {
    stats->heap_bytes = heap_top - HEAP_BASE;
    stats->used_bytes = 0;
    stats->free_bytes = 0;
    stats->largest_free = 0;
    stats->used_blocks = 0;
    stats->free_blocks = 0;
    stats->reach_bytes = 0;

    for (Block* block = first_block; block != 0; block = block->next) {
        if (block->is_free) {
            stats->free_blocks++;
            stats->free_bytes += block->size;
            if (block->size > stats->largest_free) stats->largest_free = block->size;
        } else {
            stats->used_blocks++;
            stats->used_bytes += block->size;
            stats->reach_bytes = (unsigned int)block + sizeof(Block) + block->size - HEAP_BASE;
        }
    }
}

unsigned int heap_fragmentation(const HeapStats* stats) {
    if (stats->free_bytes == 0) return 0;
    // Mianownik dzielimy przez 100, zamiast mnożyć licznik (przekręciłby się); "+ 1" chroni przed dzieleniem przez zero
    return 100 - stats->largest_free / (stats->free_bytes / 100 + 1);
}
