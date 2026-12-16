// --- PLIK: include/pmm.h ---
// Księgi Katastralne: zarządca fizycznych ramek pamięci (Physical Memory Manager)
#ifndef PMM_H_INCLUDED
#define PMM_H_INCLUDED

#include "multiboot.h"

#define PAGE_SIZE 4096                   // Jedna ramka (działka) to 4 KB

// Buduje bitmapę ramek na podstawie mapy pamięci od programu rozruchowego
void pmm_init(MultibootInfo* mbi);

// Przydziela jedną ramkę. Zwraca jej adres fizyczny albo 0, gdy pamięci zabrakło.
unsigned int pmm_alloc_frame();

// Przydziela 'count' ramek leżących jedna za drugą. Zwraca adres pierwszej albo 0.
unsigned int pmm_alloc_frames(unsigned int count);

// Oddaje ramkę (lub ciąg ramek) z powrotem do puli
void pmm_free_frame(unsigned int address);
void pmm_free_frames(unsigned int address, unsigned int count);

unsigned int pmm_free_count();           // Ile ramek jest teraz wolnych
unsigned int pmm_total_count();          // Ile ramek nadaje się w ogóle do użytku
unsigned int pmm_highest_address();      // Adres tuż za ostatnią ramką pamięci RAM

// Test: przydziela i zwalnia tysiące ramek, sprawdzając, czy nic się nie pomyliło
void pmm_self_test();

#endif
