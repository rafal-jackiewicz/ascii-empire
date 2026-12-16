// --- PLIK: include/pmm.h ---
// Księgi Katastralne: zarządca fizycznych ramek pamięci (Physical Memory Manager)
#ifndef PMM_H_INCLUDED
#define PMM_H_INCLUDED

#include "multiboot.h"
#include "types.h"

#define PAGE_SIZE 4096                   // Jedna ramka (działka) to 4 KB
// Adres początku strony, na której leży podany adres. UWAGA na pułapkę: maska 0xFFFFF000 z wersji
// 32-bitowej jest liczbą 32-bitową i po rozszerzeniu do 64 bitów WYZEROWAŁABY górną połowę adresu.
#define PAGE_BASE(address) ((uptr)(address) & ~(uptr)(PAGE_SIZE - 1))

// Buduje bitmapę ramek na podstawie mapy pamięci od programu rozruchowego
void pmm_init(MultibootInfo* mbi);

// Przydziela jedną ramkę. Zwraca jej adres fizyczny albo 0, gdy pamięci zabrakło.
uptr pmm_alloc_frame();

// Ramka dla urządzenia, które przyjmuje tylko 32-bitowe adresy buforów: zawsze spod adresu poniżej 4 GB
uptr pmm_alloc_frame_low();
// Przydziela 'count' ramek leżących jedna za drugą, poniżej 4 GB. Zwraca adres pierwszej albo 0.
uptr pmm_alloc_frames(unsigned int count);

// Oddaje ramkę (lub ciąg ramek) z powrotem do puli
void pmm_free_frame(uptr address);
void pmm_free_frames(uptr address, unsigned int count);

unsigned int pmm_free_count();           // Ile ramek jest teraz wolnych
unsigned int pmm_total_count();          // Ile ramek nadaje się w ogóle do użytku
unsigned int pmm_high_count();           // Ile z nich leży powyżej 4 GB
void pmm_all_memory_visible();           // Sygnał od vmm_init: całą pamięć RAM widać już przez okno jądra
uptr pmm_highest_address();      // Adres tuż za ostatnią ramką pamięci RAM

// Test: przydziela i zwalnia tysiące ramek, sprawdzając, czy nic się nie pomyliło
void pmm_self_test();

#endif
