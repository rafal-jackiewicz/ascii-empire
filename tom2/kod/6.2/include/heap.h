// --- PLIK: include/heap.h ---
// Geodeta po Awansie: sterta jądra z dzieleniem i scalaniem bloków
#ifndef HEAP_H_INCLUDED
#define HEAP_H_INCLUDED

void init_heap();
// malloc zwraca 0, gdy pamięci zabraknie - wynik TRZEBA sprawdzać!
void* malloc(int size);
void free(void* ptr);

// Stan sterty w liczbach
typedef struct {
    unsigned int heap_bytes;        // Ile pamięci sterta zajęła w systemie (rośnie w razie potrzeby)
    unsigned int used_bytes;        // Ile bajtów jest w tej chwili wydanych programowi
    unsigned int free_bytes;        // Ile bajtów czeka w wolnych blokach
    unsigned int largest_free;      // Największy wolny blok - tyle NAPRAWDĘ da się przydzielić naraz
    unsigned int used_blocks;       // Liczba bloków zajętych
    unsigned int free_blocks;       // Liczba bloków wolnych
    unsigned int reach_bytes;       // Zasięg: odległość od początku sterty do końca ostatniego ZAJĘTEGO bloku
} HeapStats;

void heap_get_stats(HeapStats* stats);

// Fragmentacja w procentach: jaka część wolnej pamięci leży POZA największym wolnym blokiem.
// 1% = cała wolna pamięć w jednym kawałku (0% - gdy wolnej nie ma wcale), 90% = wolnego dużo, ale w drobnych strzępach.
unsigned int heap_fragmentation(const HeapStats* stats);

// --- Stary Geodeta z tomu 1 (plik heap_old.c): zostaje w jądrze tylko do porównań ---
void old_heap_init(unsigned int start_address, unsigned int end_address);
void* old_malloc(int size);
void old_free(void* ptr);
unsigned int old_heap_bytes();      // Ile pamięci stara sterta zdążyła zająć

// Test obciążeniowy (plik heap_test.c): ten sam ciąg operacji na starej i nowej stercie
void heap_stress_test();

#endif
