// --- PLIK: src/heap.c ---
// Sterta jądra: malloc i free

#include "heap.h"

// ZNAK GEODETY (Struktura Nagłówka Bloku)
typedef struct MemoryBlock {
    int size;                   // Rozmiar przydzielonej działki
    int is_free;                // Flaga: 1 = Wolna (Na sprzedaż), 0 = Zajęta
    struct MemoryBlock* next;   // Wskaźnik (droga) do następnej działki na stercie
} MemoryBlock;

// Definiujemy, że nasza Sterta (Heap) zaczyna się od adresu 1 Megabajta w RAM
#define HEAP_START 0x100000
MemoryBlock* free_list = (MemoryBlock*) HEAP_START;

// INICJALIZACJA STERTY
void init_heap() {
    // Tworzymy tzw. korzeń (dummy root). To mały, sztucznie zajęty blok, 
    // od którego Geodeta będzie zawsze zaczynał swoje poszukiwania.
    free_list->size = 0;
    free_list->is_free = 0; 
    free_list->next = 0; // Z początku nie ma żadnych innych działek (NULL)
}

// POTĘŻNA FUNKCJA SYSTEMOWA: MALLOC
void* malloc(int size) {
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
            
            new_block->size = size;
            new_block->is_free = 0; // Nowy blok od razu oznaczamy jako zajęty
            new_block->next = 0;
            
            current->next = new_block; // Aktualizujemy ścieżkę (stary wskazuje na nowy)
            
            return (void*)(new_block + 1); // Zwracamy adres za nową tabliczką
        }
        
        // Idź do kolejnej tabliczki
        current = current->next;
    }
    return 0; // Tu nigdy nie dojdziemy: nasz Geodeta nie zna granic pola (świadome uproszczenie)
}

// POTĘŻNA FUNKCJA SYSTEMOWA: FREE
void free(void* ptr) {
    if (ptr == 0) return; // Zabezpieczenie przed błędem
    
    // Funkcja dostaje adres, gdzie stoi namiot. 
    // Aby znaleźć tabliczkę, musimy cofnąć się w pamięci o jeden krok!
    MemoryBlock* block = (MemoryBlock*)ptr - 1;
    
    block->is_free = 1; // Wywieszamy tabliczkę: "DZIAŁKA WOLNA!"
}
