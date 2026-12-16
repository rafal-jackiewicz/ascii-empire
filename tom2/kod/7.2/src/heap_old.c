// --- PLIK: src/heap_old.c ---
// Stary Geodeta: alokator z tomu 1, bez dzielenia i bez scalania bloków.
// Zostawiamy go w jądrze wyłącznie po to, żeby zmierzyć, o ile lepszy jest następca.

#include "heap.h"

// ZNAK GEODETY (Struktura Nagłówka Bloku)
typedef struct MemoryBlock {
    int size;                   // Rozmiar przydzielonej działki
    int is_free;                // Flaga: 1 = Wolna (Na sprzedaż), 0 = Zajęta
    struct MemoryBlock* next;   // Wskaźnik (droga) do następnej działki na stercie
} MemoryBlock;

static MemoryBlock* free_list = 0;
static unsigned int heap_end = 0;   // Ostatni adres, którego sterta może dotknąć

// INICJALIZACJA STERTY
void old_heap_init(unsigned int start_address, unsigned int end_address) {
    free_list = (MemoryBlock*) start_address;
    heap_end = end_address;
    // Tworzymy tzw. korzeń (dummy root). To mały, sztucznie zajęty blok, 
    // od którego Geodeta będzie zawsze zaczynał swoje poszukiwania.
    free_list->size = 0;
    free_list->is_free = 0; 
    free_list->next = 0; // Z początku nie ma żadnych innych działek (NULL)
}

// POTĘŻNA FUNKCJA SYSTEMOWA: MALLOC
void* old_malloc(int size) {
    MemoryBlock* current = free_list;
    
    // Geodeta idzie przez pole i sprawdza kolejne tabliczki
    while (current != 0) {
        // Jeśli znajdzie wolną działkę, która jest wystarczająco duża...
        if (current->is_free == 1 && current->size >= size) {
            current->is_free = 0; // ...zrywa napis "Wolne" (zajmuje działkę)
            
            // Oddaje żołnierzowi klucze do ziemi ZARAZ ZA tabliczką.
            // Zapis (current + 1) przesuwa adres pamięci o rozmiar struktury MemoryBlock.
            return (void*)(current + 1);
        }
        
        // Jeśli jesteśmy na ostatniej tabliczce i była zajęta...
        if (current->next == 0) {
            // ...tworzymy nową tabliczkę na samym końcu obozu!
            // Adres nowej to: Adres obecnej + Rozmiar tabliczki + Ziemia używana przez obecną.
            MemoryBlock* new_block = (MemoryBlock*)((char*)current + sizeof(MemoryBlock) + current->size);

            // NOWOŚĆ: czy nowa działka zmieści się w pamięci, którą naprawdę mamy?
            // (Sprawdzamy też, czy dodawanie adresów nie "przekręciło licznika" ponad 4 GB.)
            unsigned int block_end = (unsigned int)new_block + sizeof(MemoryBlock) + (unsigned int)size;
            if (size < 0 || block_end < (unsigned int)new_block || block_end - 1 > heap_end) {
                return 0;   // Brak pamięci
            }
            
            new_block->size = size;
            new_block->is_free = 0; // Nowy blok od razu oznaczamy jako zajęty
            new_block->next = 0;
            
            current->next = new_block; // Aktualizujemy ścieżkę (stary wskazuje na nowy)
            
            return (void*)(new_block + 1); // Zwracamy adres za nową tabliczką
        }
        
        // Idź do kolejnej tabliczki
        current = current->next;
    }
    return 0; // Tu dojdziemy tylko przed old_heap_init() (pusta lista); brak pamięci zgłasza kontrola wyżej
}

// POTĘŻNA FUNKCJA SYSTEMOWA: FREE
void old_free(void* ptr) {
    if (ptr == 0) return; // Zabezpieczenie przed błędem
    
    // Funkcja dostaje adres, gdzie stoi namiot. 
    // Aby znaleźć tabliczkę, musimy cofnąć się w pamięci o jeden krok!
    MemoryBlock* block = (MemoryBlock*)ptr - 1;
    
    block->is_free = 1; // Wywieszamy tabliczkę: "DZIAŁKA WOLNA!"
}

// Ile pamięci zajęła stara sterta: odległość od korzenia do końca ostatniej działki
unsigned int old_heap_bytes() {
    MemoryBlock* current = free_list;
    while (current->next != 0) current = current->next;
    return (unsigned int)current + sizeof(MemoryBlock) + current->size - (unsigned int)free_list;
}
