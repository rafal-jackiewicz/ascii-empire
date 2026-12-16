// --- PLIK: include/heap.h ---
#ifndef HEAP_H_INCLUDED
#define HEAP_H_INCLUDED

void init_heap(unsigned int start_address, unsigned int end_address);   // Granice sterty
// malloc zwraca 0, gdy pamięci zabraknie - wynik TRZEBA sprawdzać!
void* malloc(int size);
void free(void* ptr);

#endif
