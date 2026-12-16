// --- PLIK: src/vmm.c ---
// Wielka Iluzja: katalog stron, tablice stron i włączenie stronicowania

#include "kprintf.h"
#include "panic.h"
#include "timer.h"
#include "pmm.h"
#include "sync.h"
#include "vmm.h"
#include "smp.h"
#include "map.h"

// Katalog stron: 1024 wpisy po 4 bajty = równo jedna ramka.
// Każdy wpis wskazuje jedną tablicę stron (też 1024 wpisy = jedna ramka),
// a każdy wpis tablicy - jedną stronę 4 KB. Razem: 1024 * 1024 * 4 KB = 4 GB.
static unsigned int* page_directory = 0;       // Adres WIRTUALNY katalogu stron JĄDRA
static unsigned int kernel_space = 0;          // Ten sam katalog jako adres fizyczny ramki
static int kernel_tables_frozen = 0;           // 1 = w górnej połowie nie wolno już zakładać nowych tablic stron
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

// Właściwe odwzorowanie strony we wskazanym katalogu. Wołane pod blokadą vmm_lock.
static int map_page(unsigned int* directory, unsigned int virtual_address, unsigned int physical_address, unsigned int flags) {
    unsigned int dir_index = PAGE_DIR_INDEX(virtual_address);
    unsigned int table_index = PAGE_TABLE_INDEX(virtual_address);

    // Czy dla tego zakresu 4 MB istnieje już tablica stron? Jeśli nie - zakładamy ją.
    if (!(directory[dir_index] & PAGE_PRESENT)) {
        // Górna połowa jest wspólna dla wszystkich przestrzeni adresowych, bo każdy katalog
        // dostał KOPIĘ jej wpisów. Nowa tablica stron założona teraz w jednym katalogu
        // nie pojawiłaby się w pozostałych - dlatego po starcie jądra jest to zakazane.
        if (virtual_address >= KERNEL_BASE && kernel_tables_frozen) {
            panic("vmm: próba założenia nowej tablicy stron w górnej połowie po starcie jądra");
        }
        unsigned int table_frame = pmm_alloc_frame();
        if (table_frame == 0) return 0;
        clear_frame((unsigned int*)P2V(table_frame));
        directory[dir_index] = table_frame | PAGE_PRESENT | PAGE_WRITABLE;
        page_tables++;
    }

    // Prawa dostępu sprawdza procesor na OBU poziomach: strona jest dostępna dla pierścienia 3
    // tylko wtedy, gdy bit "użytkownik" ma i wpis katalogu, i wpis tablicy. Wpis katalogu
    // dostaje więc ten bit, gdy tylko choć jedna strona w jego zakresie ma go mieć.
    if (flags & PAGE_USER) directory[dir_index] |= PAGE_USER;

    // Wpis w katalogu to adres ramki z tablicą (górne 20 bitów) + flagi (dolne 12 bitów).
    // To adres FIZYCZNY - żeby zajrzeć do tablicy, musimy go zamienić na wirtualny.
    unsigned int* table = (unsigned int*)P2V(directory[dir_index] & 0xFFFFF000);
    unsigned int old_entry = table[table_index];
    table[table_index] = (physical_address & 0xFFFFF000) | (flags & 0xFFF) | PAGE_PRESENT;
    forget_translation(virtual_address);

    // Jeżeli pod tym adresem JUŻ coś było, a katalog należy do jądra, to inne procesory mogą
    // pamiętać stare tłumaczenie. Nowej strony (wpis był pusty) nikt pamiętać nie może.
    if ((old_entry & PAGE_PRESENT) && directory == page_directory) tlb_shootdown(virtual_address);
    return 1;
}

// Strona w przestrzeni jądra (górna połowa: widoczna we wszystkich przestrzeniach)
int vmm_map(unsigned int virtual_address, unsigned int physical_address, unsigned int flags) {
    spin_lock(&vmm_lock);
    int ok = map_page(page_directory, virtual_address, physical_address, flags);
    spin_unlock(&vmm_lock);
    return ok;
}

// Strona we wskazanej przestrzeni adresowej (dolna połowa: prywatna dla jednego programu)
int vmm_map_in(unsigned int space, unsigned int virtual_address, unsigned int physical_address, unsigned int flags) {
    spin_lock(&vmm_lock);
    int ok = map_page((unsigned int*)P2V(space), virtual_address, physical_address, flags);
    spin_unlock(&vmm_lock);
    return ok;
}

void vmm_unmap(unsigned int virtual_address) {
    unsigned int dir_index = PAGE_DIR_INDEX(virtual_address);
    if (!(page_directory[dir_index] & PAGE_PRESENT)) return;

    unsigned int* table = (unsigned int*)P2V(page_directory[dir_index] & 0xFFFFF000);
    table[PAGE_TABLE_INDEX(virtual_address)] = 0;
    forget_translation(virtual_address);

    // Pozostałe procesory mają własne notesy TLB i nadal pamiętają stare tłumaczenie.
    tlb_shootdown(virtual_address);
}

// Podmiana ramki "po staremu": poprawiamy tablicę stron i notes TYLKO własnego procesora.
// Tak działało vmm_map do tej pory. Zostawiamy tę funkcję wyłącznie dla pokazu "Plotka".
void vmm_remap_local_only(unsigned int virtual_address, unsigned int physical_address) {
    unsigned int* table = (unsigned int*)P2V(page_directory[PAGE_DIR_INDEX(virtual_address)] & 0xFFFFF000);
    table[PAGE_TABLE_INDEX(virtual_address)] = (physical_address & 0xFFFFF000) | PAGE_WRITABLE | PAGE_PRESENT;
    forget_translation(virtual_address);
}

static int translate_in_directory(unsigned int* directory, unsigned int virtual_address, unsigned int* physical_address) {
    // Krok 1: górne 10 bitów adresu wybiera wpis w katalogu
    unsigned int dir_entry = directory[PAGE_DIR_INDEX(virtual_address)];
    if (!(dir_entry & PAGE_PRESENT)) return 0;

    // Krok 2: środkowe 10 bitów wybiera wpis w tablicy stron
    unsigned int* table = (unsigned int*)P2V(dir_entry & 0xFFFFF000);
    unsigned int table_entry = table[PAGE_TABLE_INDEX(virtual_address)];
    if (!(table_entry & PAGE_PRESENT)) return 0;

    // Krok 3: adres ramki z wpisu + dolne 12 bitów adresu (przesunięcie w stronie)
    *physical_address = (table_entry & 0xFFFFF000) | PAGE_OFFSET(virtual_address);
    return 1;
}

int vmm_translate(unsigned int virtual_address, unsigned int* physical_address) {
    return translate_in_directory(page_directory, virtual_address, physical_address);
}

int vmm_translate_in(unsigned int space, unsigned int virtual_address, unsigned int* physical_address) {
    return translate_in_directory((unsigned int*)P2V(space), virtual_address, physical_address);
}

// Sprawdza prawa dostępu tak, jak zrobiłby to procesor dla kodu z pierścienia 3:
// bit "obecna" i bit "użytkownik" (a przy zapisie także bit "zapis") muszą być ustawione
// na OBU poziomach - we wpisie katalogu i we wpisie tablicy stron.
int vmm_user_page_ok(unsigned int virtual_address, int write) {
    unsigned int needed = PAGE_PRESENT | PAGE_USER | (write ? PAGE_WRITABLE : 0);

    // Pytamy o przestrzeń adresową, w której właśnie jesteśmy: jej katalog wskazuje rejestr CR3.
    // Wywołanie systemowe wykonuje się w przestrzeni programu, który o nie poprosił.
    unsigned int current_space;
    __asm__ volatile("mov %%cr3, %0" : "=r" (current_space));
    unsigned int* directory = (unsigned int*)P2V(current_space);

    unsigned int dir_entry = directory[PAGE_DIR_INDEX(virtual_address)];
    if ((dir_entry & needed) != needed) return 0;

    unsigned int* table = (unsigned int*)P2V(dir_entry & 0xFFFFF000);
    unsigned int table_entry = table[PAGE_TABLE_INDEX(virtual_address)];
    return (table_entry & needed) == needed;
}

// BŁĄD STRONY, KTÓRY NIE JEST BŁĘDEM
// Procesor zgłasza wyjątek nr 14, gdy program dotknie strony nieobecnej w tablicach.
// Dotąd zawsze kończyło się to ekranem awarii. Teraz najpierw pytamy: czy to nie jest
// przypadkiem strona, którą OBIECALIŚMY, ale jeszcze jej nie przydzieliliśmy?
static Spinlock fog_lock = SPINLOCK_INIT;        // Pilnuje odkrywania regionów mapy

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
        unsigned int known;

        // Dwa procesory mogą zajrzeć do tego samego nieodkrytego regionu w tej samej chwili.
        // Bez blokady oba przydzieliłyby ramkę i jedna by przepadła. Kto wejdzie drugi,
        // zobaczy, że strona już jest, i po prostu wróci do przerwanej instrukcji.
        spin_lock(&fog_lock);
        if (vmm_translate(page, &known)) {
            spin_unlock(&fog_lock);
            return 1;
        }
        unsigned int frame = pmm_alloc_frame();
        if (frame == 0) {                               // Pamięć się skończyła - to już awaria
            spin_unlock(&fog_lock);
            return 0;
        }
#ifdef FOG_PUBLISH_FIRST
        // Stara kolejność (do eksperymentów): najpierw podpinamy pustą ramkę, potem generujemy teren.
        // Inny procesor może w tym czasie przeczytać z niej śmieci - blokada go nie zatrzyma,
        // bo czytający żadnej blokady nie bierze.
        int mapped = vmm_map(page, frame, PAGE_WRITABLE);
        if (mapped) world_region_discovered((page - WORLD_BASE) / PAGE_SIZE, address, frame);
#else
        // Najpierw wypełniamy ramkę terenem (przez jej adres "fizyczny + 3 GB"), a dopiero GOTOWĄ
        // podpinamy pod adres mapy. Zasada "publikuj na końcu": dopóki strony nie ma w tablicach,
        // żaden procesor nie zobaczy jej w połowie zapisanej.
        world_region_discovered((page - WORLD_BASE) / PAGE_SIZE, address, frame);
        int mapped = vmm_map(page, frame, PAGE_WRITABLE);
#endif
        spin_unlock(&fog_lock);
        if (!mapped) {
            pmm_free_frame(frame);
            return 0;
        }
        return 1;
    }

    return 0;       // Wszystko inne (na przykład pusty wskaźnik) to prawdziwy błąd
}

unsigned int vmm_page_table_count() { return page_tables; }

// Zakłada puste tablice stron dla obszaru jądra [start, start + size)
static void reserve_kernel_tables(unsigned int start, unsigned int size) {
    for (unsigned int address = start; address < start + size; address += 0x400000) {     // Co 4 MB
        unsigned int dir_index = PAGE_DIR_INDEX(address);
        if (page_directory[dir_index] & PAGE_PRESENT) continue;
        unsigned int table_frame = pmm_alloc_frame();
        if (table_frame == 0) panic("Za mało pamięci RAM na tablice stron jądra");
        clear_frame((unsigned int*)P2V(table_frame));
        page_directory[dir_index] = table_frame | PAGE_PRESENT | PAGE_WRITABLE;
        page_tables++;
    }
}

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

    // 3. Zakładamy z góry (puste) tablice stron dla mapy świata i dla sterty. Dzięki temu
    //    górna połowa katalogu jest od tej chwili KOMPLETNA i można ją kopiować do katalogów
    //    programów: wszystkie będą wskazywać te same tablice, więc każda strona dodana później
    //    w obszarze jądra pojawi się we wszystkich przestrzeniach naraz.
    reserve_kernel_tables(WORLD_BASE, WORLD_BYTES);
    reserve_kernel_tables(HEAP_BASE, HEAP_MAX_BYTES);
    reserve_kernel_tables(DEVICE_BASE, DEVICE_BYTES);
    kernel_tables_frozen = 1;
    kernel_space = directory_frame;

    // 4. Przełączamy procesor na nowy katalog. Rejestr CR3 przyjmuje adres FIZYCZNY!
    //    Zapis do CR3 czyści przy okazji cały notes TLB. Tymczasowe odwzorowanie
    //    dolnych 4 MB znika - jądro mieszka już tylko na Wzgórzu.
    __asm__ volatile("mov %0, %%cr3" : : "r" (directory_frame));

    kprintf("Stronicowanie: katalog stron w ramce %p, %u tablic stron (%u KB)\n",
            directory_frame, page_tables, page_tables * 4);
    kprintf("  pamięć RAM 0x00000000-%p widoczna pod adresami %p-%p\n", ram_end - 1, KERNEL_BASE, P2V(ram_end - 1));
    kprintf("  bufor ramki %p widoczny pod adresem %p\n", framebuffer_physical, FRAMEBUFFER_BASE);
    return FRAMEBUFFER_BASE;
}

// ---------------------------------------------------------------------
// PRZESTRZENIE ADRESOWE PROGRAMÓW
// ---------------------------------------------------------------------

unsigned int vmm_create_address_space() {
    unsigned int space = pmm_alloc_frame();
    if (space == 0) return 0;
    unsigned int* directory = (unsigned int*)P2V(space);

    // Dolna połowa (wpisy 0-767): pusta. Program zaczyna z czystą kartą.
    for (int i = 0; i < 768; i++) directory[i] = 0;
    // Górna połowa (wpisy 768-1023): kopia wpisów jądra. Kopiujemy WPISY, nie tablice -
    // oba katalogi wskazują od teraz te same tablice stron.
    for (int i = 768; i < 1024; i++) directory[i] = page_directory[i];
    return space;
}

unsigned int vmm_destroy_address_space(unsigned int space) {
    unsigned int* directory = (unsigned int*)P2V(space);
    unsigned int released = 0;

    // Przechodzimy TYLKO po dolnej połowie: górna należy do jądra i żyje dalej
    for (int dir_index = 0; dir_index < 768; dir_index++) {
        if (!(directory[dir_index] & PAGE_PRESENT)) continue;
        unsigned int table_frame = directory[dir_index] & 0xFFFFF000;
        unsigned int* table = (unsigned int*)P2V(table_frame);
        for (int i = 0; i < 1024; i++) {
            if (table[i] & PAGE_PRESENT) {
                pmm_free_frame(table[i] & 0xFFFFF000);     // Strona programu
                released++;
            }
        }
        pmm_free_frame(table_frame);                        // Tablica stron
        released++;
    }
    pmm_free_frame(space);                                  // Sam katalog
    return released + 1;
}

// Adres FIZYCZNY katalogu stron jądra (potrzebny budzonym procesorom: wpiszą go do swojego CR3)
unsigned int vmm_kernel_directory() { return kernel_space; }

void vmm_switch_to(unsigned int space) {
    if (space == 0) space = kernel_space;
    unsigned int current_space;
    __asm__ volatile("mov %%cr3, %0" : "=r" (current_space));
    // Zapis do CR3 czyści cały notes TLB, a to kosztuje - nie robimy tego bez potrzeby
    if (current_space != space) {
        __asm__ volatile("mov %0, %%cr3" : : "r" (space));
    }
}

// REJESTRY URZĄDZEŃ MAPOWANE W PAMIĘCI (MMIO)
// Nowoczesne urządzenia nie mają portów wejścia-wyjścia: ich rejestry "udają pamięć" pod
// adresem fizycznym nadanym przez BIOS. Żeby jądro mogło po nie sięgnąć, przydzielamy im
// kolejne strony z obszaru DEVICE_BASE. Adresów nigdy nie zwalniamy - urządzeń jest garstka.
static unsigned int device_next = DEVICE_BASE;

unsigned int vmm_map_device(unsigned int physical_address, unsigned int size) {
    unsigned int offset = physical_address & 0xFFF;             // Rejestry nie muszą zaczynać się na granicy strony
    unsigned int pages = (offset + size + PAGE_SIZE - 1) / PAGE_SIZE;
    if (device_next + pages * PAGE_SIZE > DEVICE_BASE + DEVICE_BYTES) return 0;

    unsigned int virtual_address = device_next;
    for (unsigned int i = 0; i < pages; i++) {
        vmm_map(device_next, (physical_address & 0xFFFFF000) + i * PAGE_SIZE, PAGE_WRITABLE);
        device_next += PAGE_SIZE;
    }
    return virtual_address + offset;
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
