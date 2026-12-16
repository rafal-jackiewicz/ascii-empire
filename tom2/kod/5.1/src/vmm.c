// --- PLIK: src/vmm.c ---
// Wielka Iluzja: katalog stron, tablice stron i włączenie stronicowania

#include "kprintf.h"
#include "panic.h"
#include "timer.h"
#include "pmm.h"
#include "vmm.h"

// Katalog stron: 1024 wpisy po 4 bajty = równo jedna ramka.
// Każdy wpis wskazuje jedną tablicę stron (też 1024 wpisy = jedna ramka),
// a każdy wpis tablicy - jedną stronę 4 KB. Razem: 1024 * 1024 * 4 KB = 4 GB.
static unsigned int* page_directory = 0;
static unsigned int page_tables = 0;

// Wypełnia zerami całą ramkę (nowa tablica stron musi być pusta: "nic tu nie ma")
static void clear_frame(unsigned int* frame) {
    for (int i = 0; i < 1024; i++) frame[i] = 0;
}

// Każe procesorowi zapomnieć zapamiętane tłumaczenie jednej strony.
// Procesor trzyma ostatnie tłumaczenia w podręcznym notesie (TLB) i sam nie zauważy,
// że zmieniliśmy tablicę stron w pamięci!
static void forget_translation(unsigned int virtual_address) {
    __asm__ volatile("invlpg (%0)" : : "r" (virtual_address) : "memory");
}

int vmm_map(unsigned int virtual_address, unsigned int physical_address, unsigned int flags) {
    unsigned int dir_index = PAGE_DIR_INDEX(virtual_address);
    unsigned int table_index = PAGE_TABLE_INDEX(virtual_address);

    // Czy dla tego zakresu 4 MB istnieje już tablica stron? Jeśli nie - zakładamy ją.
    if (!(page_directory[dir_index] & PAGE_PRESENT)) {
        unsigned int table_frame = pmm_alloc_frame();
        if (table_frame == 0) return 0;
        clear_frame((unsigned int*)table_frame);
        page_directory[dir_index] = table_frame | PAGE_PRESENT | PAGE_WRITABLE;
        page_tables++;
    }

    // Wpis w katalogu to adres ramki z tablicą (górne 20 bitów) + flagi (dolne 12 bitów)
    unsigned int* table = (unsigned int*)(page_directory[dir_index] & 0xFFFFF000);
    table[table_index] = (physical_address & 0xFFFFF000) | (flags & 0xFFF) | PAGE_PRESENT;
    forget_translation(virtual_address);
    return 1;
}

void vmm_unmap(unsigned int virtual_address) {
    unsigned int dir_index = PAGE_DIR_INDEX(virtual_address);
    if (!(page_directory[dir_index] & PAGE_PRESENT)) return;

    unsigned int* table = (unsigned int*)(page_directory[dir_index] & 0xFFFFF000);
    table[PAGE_TABLE_INDEX(virtual_address)] = 0;
    forget_translation(virtual_address);
}

int vmm_translate(unsigned int virtual_address, unsigned int* physical_address) {
    // Krok 1: górne 10 bitów adresu wybiera wpis w katalogu
    unsigned int dir_entry = page_directory[PAGE_DIR_INDEX(virtual_address)];
    if (!(dir_entry & PAGE_PRESENT)) return 0;

    // Krok 2: środkowe 10 bitów wybiera wpis w tablicy stron
    unsigned int* table = (unsigned int*)(dir_entry & 0xFFFFF000);
    unsigned int table_entry = table[PAGE_TABLE_INDEX(virtual_address)];
    if (!(table_entry & PAGE_PRESENT)) return 0;

    // Krok 3: adres ramki z wpisu + dolne 12 bitów adresu (przesunięcie w stronie)
    *physical_address = (table_entry & 0xFFFFF000) | PAGE_OFFSET(virtual_address);
    return 1;
}

unsigned int vmm_page_table_count() { return page_tables; }

void vmm_init(unsigned int framebuffer_address, unsigned int framebuffer_bytes) {
    page_directory = (unsigned int*)pmm_alloc_frame();
    if (page_directory == 0) panic("Za mało pamięci RAM na katalog stron");
    clear_frame(page_directory);

    // 1. Pamięć RAM: adres wirtualny = adres fizyczny ("odwzorowanie tożsamościowe").
    //    Dzięki temu po włączeniu stronicowania cały dotychczasowy kod działa bez zmian.
    //    WYJĄTEK: pomijamy stronę zerową (adresy 0x0000-0x0FFF). Zostaje dziurą w tablicach,
    //    więc każde użycie pustego wskaźnika (NULL) skończy się natychmiastowym Page Fault.
    unsigned int ram_end = pmm_highest_address();
    for (unsigned int address = PAGE_SIZE; address < ram_end; address += PAGE_SIZE) {
        if (!vmm_map(address, address, PAGE_WRITABLE)) panic("Za mało pamięci RAM na tablice stron");
        if (address + PAGE_SIZE < address) break;       // Koniec 4 GB: licznik by się przekręcił
    }

    // 2. Bufor ramki karty graficznej: to nie RAM, leży wysoko (zwykle ok. 0xFD000000)
    for (unsigned int offset = 0; offset < framebuffer_bytes; offset += PAGE_SIZE) {
        vmm_map(framebuffer_address + offset, framebuffer_address + offset, PAGE_WRITABLE);
    }

    // 3. Wielki moment. Rejestr CR3 dostaje adres katalogu stron,
    //    a najstarszy bit rejestru CR0 (PG, "paging") włącza tłumaczenie adresów.
    __asm__ volatile("mov %0, %%cr3" : : "r" (page_directory));
    unsigned int cr0;
    __asm__ volatile("mov %%cr0, %0" : "=r" (cr0));
    cr0 |= 0x80000000;
    __asm__ volatile("mov %0, %%cr0" : : "r" (cr0));

    // Jeśli wykonujemy tę linię, to znaczy, że procesor przetłumaczył adres następnego
    // rozkazu przez nasze tablice - i trafił tam, gdzie trzeba.
    kprintf("Stronicowanie WŁĄCZONE: katalog stron pod %p, %u tablic stron (%u KB), pamięć 0x00001000-%p odwzorowana 1:1\n",
            page_directory, page_tables, page_tables * 4, ram_end - 1);
}

// POKAZ "DWA ADRESY"
// Bierzemy jedną ramkę i podpinamy ją pod dwa różne adresy wirtualne.
// Zapis przez pierwszy adres widać natychmiast przez drugi - bo to ta sama pamięć.
#define DEMO_ADDRESS_A 0x40000000
#define DEMO_ADDRESS_B 0x7FFFF000

void vmm_test_two_addresses() {
    unsigned int frame = pmm_alloc_frame();
    if (frame == 0) return;

    kprintf("[%u] Pokaz dwóch adresów: ramka fizyczna %p\n", global_ticks, frame);
    vmm_map(DEMO_ADDRESS_A, frame, PAGE_WRITABLE);
    vmm_map(DEMO_ADDRESS_B, frame, PAGE_WRITABLE);

    unsigned int addresses[2] = { DEMO_ADDRESS_A + 0x123, DEMO_ADDRESS_B + 0x123 };
    for (int i = 0; i < 2; i++) {
        unsigned int physical = 0;
        vmm_translate(addresses[i], &physical);
        kprintf("      adres wirtualny %p = katalog[%u], tablica[%u], przesunięcie 0x%03x  ->  adres fizyczny %p\n",
                addresses[i], PAGE_DIR_INDEX(addresses[i]), PAGE_TABLE_INDEX(addresses[i]),
                PAGE_OFFSET(addresses[i]), physical);
    }

    volatile unsigned int* a = (volatile unsigned int*)addresses[0];
    volatile unsigned int* b = (volatile unsigned int*)addresses[1];
    *a = 1410;
    kprintf("      zapisuję 1410 pod %p, czytam spod %p: %u\n", a, b, *b);
    *b = 1791;
    kprintf("      zapisuję 1791 pod %p, czytam spod %p: %u\n", b, a, *a);
    int ok = (*a == 1791 && *b == 1791);

    // Sprzątamy: usuwamy oba odwzorowania i oddajemy ramkę
    vmm_unmap(DEMO_ADDRESS_A);
    vmm_unmap(DEMO_ADDRESS_B);
    pmm_free_frame(frame);
    unsigned int physical;
    if (vmm_translate(DEMO_ADDRESS_A, &physical)) ok = 0;
    kprintf("[%u] Pokaz dwóch adresów: %s\n", global_ticks, ok ? "ZALICZONY" : "BŁĄD!");
}
