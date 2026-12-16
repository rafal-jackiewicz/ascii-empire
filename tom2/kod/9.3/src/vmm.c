// --- PLIK: src/vmm.c ---
// Wielka Iluzja: katalog stron, tablice stron i włączenie stronicowania

#include "kprintf.h"
#include "panic.h"
#include "timer.h"
#include "pmm.h"
#include "sync.h"
#include "vmm.h"
#include "map.h"

// Katalog stron: 1024 wpisy po 4 bajty = równo jedna ramka.
// Każdy wpis wskazuje jedną tablicę stron (też 1024 wpisy = jedna ramka),
// a każdy wpis tablicy - jedną stronę 4 KB. Razem: 1024 * 1024 * 4 KB = 4 GB.
static unsigned int* page_directory = 0;       // Adres WIRTUALNY katalogu stron
static unsigned int page_tables = 0;
static Spinlock vmm_lock = SPINLOCK_INIT;      // Pilnuje katalogu i tablic stron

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
    spin_lock(&vmm_lock);
    unsigned int dir_index = PAGE_DIR_INDEX(virtual_address);
    unsigned int table_index = PAGE_TABLE_INDEX(virtual_address);

    // Czy dla tego zakresu 4 MB istnieje już tablica stron? Jeśli nie - zakładamy ją.
    if (!(page_directory[dir_index] & PAGE_PRESENT)) {
        unsigned int table_frame = pmm_alloc_frame();
        if (table_frame == 0) {
            spin_unlock(&vmm_lock);
            return 0;
        }
        clear_frame((unsigned int*)P2V(table_frame));
        page_directory[dir_index] = table_frame | PAGE_PRESENT | PAGE_WRITABLE;
        page_tables++;
    }

    // Prawa dostępu sprawdza procesor na OBU poziomach: strona jest dostępna dla pierścienia 3
    // tylko wtedy, gdy bit "użytkownik" ma i wpis katalogu, i wpis tablicy. Wpis katalogu
    // dostaje więc ten bit, gdy tylko choć jedna strona w jego zakresie ma go mieć.
    if (flags & PAGE_USER) page_directory[dir_index] |= PAGE_USER;


    // Wpis w katalogu to adres ramki z tablicą (górne 20 bitów) + flagi (dolne 12 bitów).
    // To adres FIZYCZNY - żeby zajrzeć do tablicy, musimy go zamienić na wirtualny.
    unsigned int* table = (unsigned int*)P2V(page_directory[dir_index] & 0xFFFFF000);
    table[table_index] = (physical_address & 0xFFFFF000) | (flags & 0xFFF) | PAGE_PRESENT;
    forget_translation(virtual_address);
    spin_unlock(&vmm_lock);
    return 1;
}

void vmm_unmap(unsigned int virtual_address) {
    unsigned int dir_index = PAGE_DIR_INDEX(virtual_address);
    if (!(page_directory[dir_index] & PAGE_PRESENT)) return;

    unsigned int* table = (unsigned int*)P2V(page_directory[dir_index] & 0xFFFFF000);
    table[PAGE_TABLE_INDEX(virtual_address)] = 0;
    forget_translation(virtual_address);
}

int vmm_translate(unsigned int virtual_address, unsigned int* physical_address) {
    // Krok 1: górne 10 bitów adresu wybiera wpis w katalogu
    unsigned int dir_entry = page_directory[PAGE_DIR_INDEX(virtual_address)];
    if (!(dir_entry & PAGE_PRESENT)) return 0;

    // Krok 2: środkowe 10 bitów wybiera wpis w tablicy stron
    unsigned int* table = (unsigned int*)P2V(dir_entry & 0xFFFFF000);
    unsigned int table_entry = table[PAGE_TABLE_INDEX(virtual_address)];
    if (!(table_entry & PAGE_PRESENT)) return 0;

    // Krok 3: adres ramki z wpisu + dolne 12 bitów adresu (przesunięcie w stronie)
    *physical_address = (table_entry & 0xFFFFF000) | PAGE_OFFSET(virtual_address);
    return 1;
}

// Sprawdza prawa dostępu tak, jak zrobiłby to procesor dla kodu z pierścienia 3:
// bit "obecna" i bit "użytkownik" (a przy zapisie także bit "zapis") muszą być ustawione
// na OBU poziomach - we wpisie katalogu i we wpisie tablicy stron.
int vmm_user_page_ok(unsigned int virtual_address, int write) {
    unsigned int needed = PAGE_PRESENT | PAGE_USER | (write ? PAGE_WRITABLE : 0);

    unsigned int dir_entry = page_directory[PAGE_DIR_INDEX(virtual_address)];
    if ((dir_entry & needed) != needed) return 0;

    unsigned int* table = (unsigned int*)P2V(dir_entry & 0xFFFFF000);
    unsigned int table_entry = table[PAGE_TABLE_INDEX(virtual_address)];
    return (table_entry & needed) == needed;
}

// BŁĄD STRONY, KTÓRY NIE JEST BŁĘDEM
// Procesor zgłasza wyjątek nr 14, gdy program dotknie strony nieobecnej w tablicach.
// Dotąd zawsze kończyło się to ekranem awarii. Teraz najpierw pytamy: czy to nie jest
// przypadkiem strona, którą OBIECALIŚMY, ale jeszcze jej nie przydzieliliśmy?
int vmm_handle_page_fault(unsigned int address, unsigned int error_code) {
    // Bit 0 kodu błędu = 1 oznacza, że strona istnieje, a złamano jej prawa dostępu.
    // Tego nie naprawiamy.
    if (error_code & 1) return 0;

    // Bit 2 = 1 oznacza, że błąd spowodował kod z pierścienia 3. Programowi użytkownika
    // niczego tu nie naprawiamy: nie może nas zmusić do przydzielania pamięci jądra.
    if (error_code & 4) return 0;

    // Adres w obszarze mapy świata: ktoś właśnie zajrzał do nieodkrytego regionu
    if (address >= WORLD_BASE && address < WORLD_BASE + WORLD_BYTES) {
        unsigned int page = address & 0xFFFFF000;
        unsigned int frame = pmm_alloc_frame();
        if (frame == 0) return 0;                       // Pamięć się skończyła - to już awaria
        if (!vmm_map(page, frame, PAGE_WRITABLE)) {
            pmm_free_frame(frame);
            return 0;
        }
        // Strona jest już na miejscu, więc generator terenu może po niej pisać
        world_region_discovered((page - WORLD_BASE) / PAGE_SIZE, address, frame);
        return 1;
    }

    return 0;       // Wszystko inne (na przykład pusty wskaźnik) to prawdziwy błąd
}

unsigned int vmm_page_table_count() { return page_tables; }

unsigned int vmm_init(unsigned int framebuffer_physical, unsigned int framebuffer_bytes) {
    // W tej chwili działamy jeszcze na tymczasowych tablicach z kernel_entry.asm
    // (pierwsze 4 MB widoczne pod dwoma adresami). Budujemy tablice docelowe.
    unsigned int directory_frame = pmm_alloc_frame();
    if (directory_frame == 0) panic("Za mało pamięci RAM na katalog stron");
    page_directory = (unsigned int*)P2V(directory_frame);
    clear_frame(page_directory);

    // 1. Cała pamięć RAM (do 512 MB) trafia pod adresy "fizyczny + 3 GB".
    //    W dolnej połowie nie odwzorowujemy NICZEGO - więc pusty wskaźnik (NULL)
    //    i każdy inny mały adres to natychmiastowy Page Fault.
    unsigned int ram_end = pmm_highest_address();
    for (unsigned int address = 0; address < ram_end; address += PAGE_SIZE) {
        if (!vmm_map(P2V(address), address, PAGE_WRITABLE)) panic("Za mało pamięci RAM na tablice stron");
    }

    // 2. Bufor ramki karty graficznej dostaje własny adres wirtualny
    for (unsigned int offset = 0; offset < framebuffer_bytes; offset += PAGE_SIZE) {
        vmm_map(FRAMEBUFFER_BASE + offset, framebuffer_physical + offset, PAGE_WRITABLE);
    }

    // 3. Przełączamy procesor na nowy katalog. Rejestr CR3 przyjmuje adres FIZYCZNY!
    //    Zapis do CR3 czyści przy okazji cały notes TLB. Tymczasowe odwzorowanie
    //    dolnych 4 MB znika - jądro mieszka już tylko na Wzgórzu.
    __asm__ volatile("mov %0, %%cr3" : : "r" (directory_frame));

    kprintf("Stronicowanie: katalog stron w ramce %p, %u tablic stron (%u KB)\n",
            directory_frame, page_tables, page_tables * 4);
    kprintf("  pamięć RAM 0x00000000-%p widoczna pod adresami %p-%p\n", ram_end - 1, KERNEL_BASE, P2V(ram_end - 1));
    kprintf("  bufor ramki %p widoczny pod adresem %p\n", framebuffer_physical, FRAMEBUFFER_BASE);
    return FRAMEBUFFER_BASE;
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
