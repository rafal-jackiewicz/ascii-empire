// --- PLIK: include/slab.h ---
// Koszary: alokator płytowy (slab) dla wielu obiektów jednego rozmiaru
#ifndef SLAB_H_INCLUDED
#define SLAB_H_INCLUDED

typedef struct SlabCache SlabCache;

// Zakłada koszary dla obiektów o podanym rozmiarze. 'name' trafia do raportów.
SlabCache* slab_cache_create(const char* name, unsigned int object_size);

// Przydziela jeden obiekt (0 = brak pamięci). Zawartość obiektu jest przypadkowa!
void* slab_alloc(SlabCache* cache);

// Oddaje obiekt do koszar, z których pochodzi
void slab_free(SlabCache* cache, void* object);

unsigned int slab_used_objects(SlabCache* cache);    // Ile obiektów jest teraz w użyciu
unsigned int slab_page_count(SlabCache* cache);      // Ile płyt (ramek 4 KB) zajmują koszary

void slab_report();                                  // Wypisuje stan wszystkich koszar do dziennika
void slab_benchmark();                               // Wyścig: koszary kontra malloc

#endif
