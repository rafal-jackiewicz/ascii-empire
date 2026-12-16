// --- PLIK: include/heap.h ---
#ifndef HEAP_H_INCLUDED
#define HEAP_H_INCLUDED

void init_heap(unsigned int start_address);   // Sterta zaczyna się pod podanym adresem
void* malloc(int size);
void free(void* ptr);

#endif
