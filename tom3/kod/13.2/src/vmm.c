// --- PLIK: src/vmm.c ---
// Wielka Iluzja w 64 bitach: cztery poziomy tablic stron
//
// W trybie 32-bitowym adres dzieliliśmy na 10 + 10 + 12 bitów i szliśmy przez dwie tablice.
// Teraz adres ma 48 znaczących bitów, dzielonych na 9 + 9 + 9 + 9 + 12, a tablic jest cztery:
//   PML4 -> PDPT -> PD -> PT -> strona 4 KB
// Każda tablica to nadal jedna ramka, ale wpis ma 8 bajtów, więc mieści się ich 512, nie 1024.
// Sama zasada się nie zmieniła: wpis to adres FIZYCZNY niższej tablicy (albo strony) plus flagi.

#include "kprintf.h"
#include "panic.h"
#include "timer.h"
#include "pmm.h"
#include "sync.h"
#include "vmm.h"
#include "smp.h"
#include "map.h"
#include "cpuid.h"

#define ENTRIES 512
#define HUGE_PAGE_SIZE 0x200000ul               // Duża strona: 2 MB (jeden wpis poziomu 2)

static u64* kernel_pml4 = 0;                    // Adres WIRTUALNY tablicy najwyższego poziomu JĄDRA
static uptr kernel_space = 0;                   // Ta sama tablica jako adres fizyczny ramki
static int kernel_tables_frozen = 0;            // 1 = w górnej połowie PML4 nie wolno już zakładać nowych wpisów
static unsigned int page_tables = 0;
static Spinlock vmm_lock = SPINLOCK_INIT;       // Pilnuje wszystkich tablic stron
static u64 nx_bit = 0;                          // PAGE_NX_BIT, jeśli procesor umie zakaz wykonywania; inaczej 0

// Granice sekcji jądra ze skryptu Linkera (adresy wirtualne)
extern char _text_start[], _text_end[], _rodata_start[], _rodata_end[], _kernel_end[];

// Zamienia nasze flagi na bity wpisu: dolne 12 bitów wprost, a brak PAGE_EXECUTE na bit NX
static u64 entry_bits(unsigned int flags) {
    return (flags & 0xFFF) | ((flags & PAGE_EXECUTE) ? 0 : nx_bit);
}

static void clear_table(u64* table) {
    for (int i = 0; i < ENTRIES; i++) table[i] = 0;
}

// Każe procesorowi zapomnieć zapamiętane tłumaczenie jednej strony (notes TLB)
static void forget_translation(uptr virtual_address) {
    __asm__ volatile("invlpg (%0)" : : "r" (virtual_address) : "memory");
}

static uptr read_cr3(void) {
    uptr value;
    __asm__ volatile("mov %%cr3, %0" : "=r" (value));
    return value & PAGE_ADDRESS_MASK;           // Dolne bity CR3 to flagi, nie adres
}

// Adres wirtualny tablicy, na którą wskazuje wpis
static u64* table_of(u64 entry) {
    return (u64*)P2V(entry & PAGE_ADDRESS_MASK);
}

// JEDEN KROK W DÓŁ: z tablicy 'table' przez wpis 'index' do tablicy niższego poziomu.
// Jeśli wpisu nie ma, a wolno nam tworzyć - zakładamy pustą tablicę. Zwraca 0, gdy tablicy
// nie ma (i nie tworzymy) albo gdy zabrakło pamięci.
static u64* step_down(u64* table, unsigned int index, int create, unsigned int flags) {
    if (!(table[index] & PAGE_PRESENT)) {
        if (!create) return 0;
        uptr frame = pmm_alloc_frame();
        if (frame == 0) return 0;
        clear_table((u64*)P2V(frame));
        table[index] = frame | PAGE_PRESENT | PAGE_WRITABLE;
        page_tables++;
    }
    if (table[index] & PAGE_HUGE) return 0;     // To duża strona, nie tablica: niżej nie ma już nic
    // Prawa dostępu procesor sprawdza na KAŻDYM poziomie. Strona jest dostępna dla pierścienia 3
    // tylko wtedy, gdy bit "użytkownik" mają wszystkie cztery wpisy po drodze.
    if (flags & PAGE_USER) table[index] |= PAGE_USER;
    return table_of(table[index]);
}

// Droga przez cztery poziomy do wpisu opisującego jedną stronę 4 KB. Zwraca adres tego wpisu.
static u64* find_entry(u64* pml4, uptr virtual_address, int create, unsigned int flags) {
    unsigned int top = PML4_INDEX(virtual_address);
    // Górna połowa PML4 jest wspólna dla wszystkich przestrzeni adresowych, bo każda dostała KOPIĘ
    // jej wpisów. Nowy wpis założony po starcie w jednej tablicy nie pojawiłby się w pozostałych.
    // Niższe poziomy takiego kłopotu nie mają: wszystkie kopie wskazują te same tablice PDPT.
    if (create && top >= ENTRIES / 2 && kernel_tables_frozen && !(pml4[top] & PAGE_PRESENT)) {
        panic("vmm: próba założenia nowego wpisu w górnej połowie PML4 po starcie jądra");
    }
    u64* pdpt = step_down(pml4, top, create, flags);
    if (pdpt == 0) return 0;
    u64* pd = step_down(pdpt, PDPT_INDEX(virtual_address), create, flags);
    if (pd == 0) return 0;
    u64* pt = step_down(pd, PD_INDEX(virtual_address), create, flags);
    if (pt == 0) return 0;
    return &pt[PT_INDEX(virtual_address)];
}

// Właściwe odwzorowanie strony we wskazanej przestrzeni. Wołane pod blokadą vmm_lock.
static int map_page(u64* pml4, uptr virtual_address, uptr physical_address, unsigned int flags) {
    u64* entry = find_entry(pml4, virtual_address, 1, flags);
    if (entry == 0) return 0;
    u64 old_entry = *entry;
    *entry = (physical_address & PAGE_ADDRESS_MASK) | entry_bits(flags) | PAGE_PRESENT;
    forget_translation(virtual_address);
    // Jeżeli pod tym adresem JUŻ coś było, a przestrzeń należy do jądra, to inne procesory mogą
    // pamiętać stare tłumaczenie. Nowej strony (wpis był pusty) nikt pamiętać nie może.
    if ((old_entry & PAGE_PRESENT) && pml4 == kernel_pml4) tlb_shootdown(virtual_address);
    return 1;
}

// Strona w przestrzeni jądra (górna połowa: widoczna we wszystkich przestrzeniach)
int vmm_map(uptr virtual_address, uptr physical_address, unsigned int flags) {
    spin_lock(&vmm_lock);
    int ok = map_page(kernel_pml4, virtual_address, physical_address, flags);
    spin_unlock(&vmm_lock);
    return ok;
}

// Strona we wskazanej przestrzeni adresowej (dolna połowa: prywatna dla jednego programu)
int vmm_map_in(uptr space, uptr virtual_address, uptr physical_address, unsigned int flags) {
    spin_lock(&vmm_lock);
    int ok = map_page((u64*)P2V(space), virtual_address, physical_address, flags);
    spin_unlock(&vmm_lock);
    return ok;
}

void vmm_unmap(uptr virtual_address) {
    u64* entry = find_entry(kernel_pml4, virtual_address, 0, 0);
    if (entry == 0) return;
    *entry = 0;
    forget_translation(virtual_address);
    // Pozostałe procesory mają własne notesy TLB i nadal pamiętają stare tłumaczenie.
    tlb_shootdown(virtual_address);
}

// Podmiana ramki "po staremu": poprawiamy tablicę stron i notes TYLKO własnego procesora.
// Zostawiamy tę funkcję wyłącznie dla pokazu "Plotka".
void vmm_remap_local_only(uptr virtual_address, uptr physical_address) {
    u64* entry = find_entry(kernel_pml4, virtual_address, 0, 0);
    if (entry == 0) return;
    *entry = (physical_address & PAGE_ADDRESS_MASK) | entry_bits(PAGE_WRITABLE) | PAGE_PRESENT;
    forget_translation(virtual_address);
}

// TŁUMACZENIE - krok po kroku tak, jak robi to procesor.
static int translate_in(u64* pml4, uptr virtual_address, uptr* physical_address) {
    u64 entry = pml4[PML4_INDEX(virtual_address)];              // Poziom 4
    if (!(entry & PAGE_PRESENT)) return 0;
    entry = table_of(entry)[PDPT_INDEX(virtual_address)];       // Poziom 3
    if (!(entry & PAGE_PRESENT)) return 0;
    entry = table_of(entry)[PD_INDEX(virtual_address)];         // Poziom 2
    if (!(entry & PAGE_PRESENT)) return 0;
    if (entry & PAGE_HUGE) {
        // Duża strona: tłumaczenie kończy się poziom wcześniej, a przesunięcie ma 21 bitów zamiast 12
        *physical_address = (entry & PAGE_ADDRESS_MASK & ~(HUGE_PAGE_SIZE - 1)) | (virtual_address & (HUGE_PAGE_SIZE - 1));
        return 1;
    }
    entry = table_of(entry)[PT_INDEX(virtual_address)];         // Poziom 1
    if (!(entry & PAGE_PRESENT)) return 0;
    *physical_address = (entry & PAGE_ADDRESS_MASK) | PAGE_OFFSET(virtual_address);
    return 1;
}

// Prawa strony we wskazanej przestrzeni (potrzebne, gdy dwa segmenty programu dzielą jedną stronę)
unsigned int vmm_page_flags_in(uptr space, uptr virtual_address) {
    u64* entry = find_entry((u64*)P2V(space), virtual_address, 0, 0);
    if (entry == 0 || !(*entry & PAGE_PRESENT)) return 0;
    return (unsigned int)(*entry & (PAGE_PRESENT | PAGE_WRITABLE | PAGE_USER | PAGE_EXECUTE));
}

int vmm_nx_enabled() { return nx_bit != 0; }

int vmm_translate(uptr virtual_address, uptr* physical_address) {
    return translate_in(kernel_pml4, virtual_address, physical_address);
}

int vmm_translate_in(uptr space, uptr virtual_address, uptr* physical_address) {
    return translate_in((u64*)P2V(space), virtual_address, physical_address);
}

// Sprawdza prawa dostępu tak, jak zrobiłby to procesor dla kodu z pierścienia 3:
// bit "obecna" i bit "użytkownik" (a przy zapisie także bit "zapis") muszą być ustawione
// na WSZYSTKICH czterech poziomach.
int vmm_user_page_ok(uptr virtual_address, int write) {
    u64 needed = PAGE_PRESENT | PAGE_USER | (write ? PAGE_WRITABLE : 0);
    if (virtual_address >= USER_LIMIT) return 0;    // Adres spoza dolnej połowy nigdy nie należy do programu
    // Pytamy o przestrzeń adresową, w której właśnie jesteśmy: jej PML4 wskazuje rejestr CR3.
    u64* table = (u64*)P2V(read_cr3());
    u64 entry = table[PML4_INDEX(virtual_address)];
    if ((entry & needed) != needed) return 0;
    entry = table_of(entry)[PDPT_INDEX(virtual_address)];
    if ((entry & needed) != needed) return 0;
    entry = table_of(entry)[PD_INDEX(virtual_address)];
    if ((entry & needed) != needed) return 0;
    entry = table_of(entry)[PT_INDEX(virtual_address)];
    return (entry & needed) == needed;
}

// BŁĄD STRONY, KTÓRY NIE JEST BŁĘDEM
// Procesor zgłasza wyjątek nr 14, gdy program dotknie strony nieobecnej w tablicach.
// Najpierw pytamy: czy to nie jest strona, którą OBIECALIŚMY, ale jeszcze jej nie przydzieliliśmy?
static Spinlock fog_lock = SPINLOCK_INIT;       // Pilnuje odkrywania regionów mapy

int vmm_handle_page_fault(uptr address, unsigned int error_code) {
    // Bit 0 kodu błędu = 1: strona istnieje, a złamano jej prawa dostępu. Tego nie naprawiamy.
    if (error_code & 1) return 0;
    // Bit 2 = 1: błąd spowodował kod z pierścienia 3. Programowi użytkownika niczego nie naprawiamy.
    if (error_code & 4) return 0;

    // Adres w obszarze mapy świata: ktoś właśnie zajrzał do nieodkrytego regionu
    if (address >= WORLD_BASE && address < WORLD_BASE + WORLD_BYTES) {
        uptr page = address & ~(uptr)0xFFF;
        uptr known;
        // Dwa procesory mogą zajrzeć do tego samego nieodkrytego regionu w tej samej chwili.
        // Kto wejdzie drugi, zobaczy, że strona już jest, i wróci do przerwanej instrukcji.
        spin_lock(&fog_lock);
        if (vmm_translate(page, &known)) {
            spin_unlock(&fog_lock);
            return 1;
        }
        uptr frame = pmm_alloc_frame();
        if (frame == 0) {                               // Pamięć się skończyła - to już awaria
            spin_unlock(&fog_lock);
            return 0;
        }
#ifdef FOG_PUBLISH_FIRST
        // Stara kolejność (do eksperymentów): najpierw podpinamy pustą ramkę, potem generujemy teren.
        int mapped = vmm_map(page, frame, PAGE_WRITABLE);
        if (mapped) world_region_discovered((unsigned int)((page - WORLD_BASE) / PAGE_SIZE), address, frame);
#else
        // Zasada "publikuj na końcu": najpierw wypełniamy ramkę terenem, dopiero GOTOWĄ podpinamy.
        world_region_discovered((unsigned int)((page - WORLD_BASE) / PAGE_SIZE), address, frame);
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

// Zakłada z góry wpis PML4 (pustą tablicę poziomu 3) dla obszaru jądra zaczynającego się pod 'start'
static void reserve_kernel_region(uptr start) {
    unsigned int index = PML4_INDEX(start);
    if (kernel_pml4[index] & PAGE_PRESENT) return;
    uptr frame = pmm_alloc_frame();
    if (frame == 0) panic("Za mało pamięci RAM na tablice stron jądra");
    clear_table((u64*)P2V(frame));
    kernel_pml4[index] = frame | PAGE_PRESENT | PAGE_WRITABLE;
    page_tables++;
}

// REJESTR PAT I ZAPIS ŁĄCZONY (rozdział 13.1)
// Pamięć ekranu to nie RAM: każdy zapis wędruje do karty graficznej. Procesor może taką pamięć
// traktować na kilka sposobów. Dwa nas obchodzą:
//   "bez buforowania" (UC)  - każdy zapis osobno i natychmiast; tak firmware zostawia pamięć urządzeń,
//   "zapis łączony" (WC)    - procesor zbiera sąsiednie zapisy w 64-bajtowe paczki i wysyła je naraz.
// Dla obrazu kopiowanego linia po linii drugi sposób jest jak stworzony - o ile kolejność i chwila
// pojedynczych zapisów nie mają znaczenia (dla rejestrów urządzeń MAJĄ; dla pikseli nie).
// Sposób wybiera się na stronę, przez tablicę PAT: rejestr modelowy 0x277, osiem pozycji po bajcie.
// Po włączeniu procesora pozycje 4-7 powtarzają pozycje 0-3, więc pozycji 4 nikt nie używa -
// możemy ją zmienić bez wpływu na resztę. Wartość 1 = zapis łączony.
// Każdy procesor ma WŁASNY rejestr PAT: funkcję woła procesor startowy i każdy budzony.
#define MSR_PAT 0x277
int write_combine_on = 0;

int pat_init(int allowed) {
    if (!allowed) return 0;
    unsigned int a, b, c, d;
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(1), "c"(0));
    if (!(d & (1u << 16))) return 0;                    // CPUID.1:EDX bit 16 - procesor zna tablicę PAT
    unsigned int low, high;
    __asm__ volatile("rdmsr" : "=a"(low), "=d"(high) : "c"(MSR_PAT));
    high = (high & ~0xFFu) | 0x01;                      // Pozycja 4 to najmłodszy bajt górnej połowy
    __asm__ volatile("wrmsr" : : "a"(low), "d"(high), "c"(MSR_PAT));
    return 1;
}

// Bieżąca zawartość rejestru PAT (do raportu); 0, jeśli procesor go nie ma
u64 pat_read() {
    unsigned int a, b, c, d, low, high;
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(1), "c"(0));
    if (!(d & (1u << 16))) return 0;
    __asm__ volatile("rdmsr" : "=a"(low), "=d"(high) : "c"(MSR_PAT));
    return ((u64)high << 32) | low;
}

uptr vmm_init(uptr framebuffer_physical, unsigned int framebuffer_bytes) {
    // W tej chwili działamy jeszcze na tymczasowych tablicach z kernel_entry.asm
    // (pierwszy gigabajt widoczny pod dwoma adresami). Budujemy tablice docelowe.
    uptr pml4_frame = pmm_alloc_frame();
    if (pml4_frame == 0) panic("Za mało pamięci RAM na tablicę PML4");
    kernel_pml4 = (u64*)P2V(pml4_frame);
    clear_table(kernel_pml4);
    page_tables++;

    // 0. ZAKAZ WYKONYWANIA. Bit NX we wpisie działa dopiero po ustawieniu bitu NXE (nr 11) w rejestrze
    //    EFER; bez tego jest bitem zarezerwowanym i każdy wpis, który go zawiera, wywołuje błąd strony.
    if (cpu_features.nx) {
        unsigned int low, high;
        __asm__ volatile("rdmsr" : "=a" (low), "=d" (high) : "c" (0xC0000080));
        __asm__ volatile("wrmsr" : : "a" (low | (1u << 11)), "d" (high), "c" (0xC0000080));
        nx_bit = PAGE_NX_BIT;
    }

    // 1. Cała pamięć RAM trafia pod adresy "fizyczny + KERNEL_BASE" - DUŻYMI stronami po 2 MB,
    //    z prawem zapisu i z ZAKAZEM wykonywania: to są dane. W dolnej połowie nie odwzorowujemy
    //    NICZEGO, więc pusty wskaźnik to nadal natychmiastowy Page Fault.
    //    Wyjątkiem są te duże strony, w których leży samo jądro: je kroimy na zwykłe strony 4 KB,
    //    bo każda sekcja jądra ma dostać inne prawa (punkt 1b).
    uptr ram_end = (pmm_highest_address() + HUGE_PAGE_SIZE - 1) & ~(HUGE_PAGE_SIZE - 1);
    uptr image_start = V2P(_text_start) & ~(HUGE_PAGE_SIZE - 1);
    uptr image_end = (V2P(_kernel_end) + HUGE_PAGE_SIZE - 1) & ~(HUGE_PAGE_SIZE - 1);
    unsigned int huge_pages = 0;
    for (uptr address = 0; address < ram_end; address += HUGE_PAGE_SIZE) {
        if (address >= image_start && address < image_end) continue;
        uptr virtual_address = P2V(address);
        u64* pdpt = step_down(kernel_pml4, PML4_INDEX(virtual_address), 1, 0);
        u64* pd = (pdpt != 0) ? step_down(pdpt, PDPT_INDEX(virtual_address), 1, 0) : 0;
        if (pd == 0) panic("Za mało pamięci RAM na tablice stron");
        pd[PD_INDEX(virtual_address)] = address | PAGE_PRESENT | PAGE_WRITABLE | PAGE_HUGE | nx_bit;
        huge_pages++;
    }

    // 1b. Jądro: zasada "W albo X" - żadna strona nie jest jednocześnie zapisywalna i wykonywalna.
    //       kod (.text)        czytanie + wykonywanie, BEZ zapisu
    //       stałe (.rodata)    samo czytanie
    //       wszystko inne      czytanie + zapis, bez wykonywania (zmienne, stos, pamięć wokół jądra)
    for (uptr address = image_start; address < image_end; address += PAGE_SIZE) {
        uptr virtual_address = P2V(address);
        unsigned int flags = PAGE_WRITABLE;
        if (virtual_address >= (uptr)_text_start && virtual_address < (uptr)_text_end) flags = PAGE_EXECUTE;
        else if (virtual_address >= (uptr)_rodata_start && virtual_address < (uptr)_rodata_end) flags = 0;
        if (!map_page(kernel_pml4, virtual_address, address, flags)) panic("Za mało pamięci RAM na tablice stron");
    }

    // 2. Bufor ramki karty graficznej dostaje własny adres wirtualny (zwykłymi stronami 4 KB)
    for (uptr offset = 0; offset < framebuffer_bytes; offset += PAGE_SIZE) {
        if (!map_page(kernel_pml4, FRAMEBUFFER_BASE + offset, framebuffer_physical + offset, PAGE_WRITABLE | (write_combine_on ? PAGE_WRITE_COMBINE : 0))) panic("Za mało pamięci RAM na tablice stron");
    }

    // 3. Każdy obszar jądra dostaje z góry swój wpis w PML4. Dzięki temu górna połowa tej tablicy
    //    jest od teraz KOMPLETNA i można ją kopiować do przestrzeni programów: wszystkie kopie
    //    wskazują te same tablice niższych poziomów, więc strona dodana później w obszarze jądra
    //    pojawi się we wszystkich przestrzeniach naraz.
    reserve_kernel_region(WORLD_BASE);
    reserve_kernel_region(HEAP_BASE);
    reserve_kernel_region(DEVICE_BASE);
    reserve_kernel_region(DEMO_BASE);
    kernel_tables_frozen = 1;
    kernel_space = pml4_frame;

    // 4. Przełączamy procesor na nowe tablice. Rejestr CR3 przyjmuje adres FIZYCZNY.
    //    Tymczasowe odwzorowanie dolnego gigabajta znika - jądro mieszka już tylko na Wzgórzu.
    __asm__ volatile("mov %0, %%cr3" : : "r" (pml4_frame));

    // 5. Bit WP (nr 16) rejestru CR0: bez niego pierścień 0 pisze po stronach "tylko do odczytu",
    //    jakby zakazu nie było. Z nim własnych stałych i własnego kodu nie nadpisze nawet jądro.
    // Docelowe tablice pokazują całą pamięć RAM: zarządca ramek może odtąd rozdawać ją całą
    pmm_all_memory_visible();

    uptr cr0;
    __asm__ volatile("mov %%cr0, %0" : "=r" (cr0));
    __asm__ volatile("mov %0, %%cr0" : : "r" (cr0 | (1ul << 16)));

    kprintf("Stronicowanie: 4 poziomy, tablica PML4 w ramce %p, %u tablic stron (%u KB)\n",
            (void*)pml4_frame, page_tables, page_tables * 4);
    kprintf("  pamięć RAM 0-%p widoczna od adresu %p, dużymi stronami po 2 MB (%u stron)\n",
            (void*)(ram_end - 1), (void*)KERNEL_BASE, huge_pages);
    kprintf("  jądro stronami 4 KB: kod %p-%p (czytanie i wykonywanie), stałe %p-%p (samo czytanie), reszta do zapisu\n",
            (void*)_text_start, (void*)(_text_end - 1), (void*)_rodata_start, (void*)(_rodata_end - 1));
    kprintf("  zakaz wykonywania danych (bit NX): %s; ochrona przed zapisem także dla jądra (bit WP): tak\n",
            nx_bit ? "włączony" : "procesor go nie ma");
    kprintf("  bufor ramki %p widoczny pod adresem %p, sposób zapisu: %s\n", (void*)framebuffer_physical, (void*)FRAMEBUFFER_BASE,
            write_combine_on ? "łączony (WC, pozycja 4 tablicy PAT)" : "jak zostawiło firmware");
    kprintf("  rejestr PAT: 0x%016lx (piąty bajt od prawej to pozycja nr 4: 01 = zapis łączony, 06 = zwykłe buforowanie)\n", (unsigned long)pat_read());
    return FRAMEBUFFER_BASE;
}

// ---------------------------------------------------------------------
// PRZESTRZENIE ADRESOWE PROGRAMÓW
// ---------------------------------------------------------------------
uptr vmm_create_address_space() {
    uptr space = pmm_alloc_frame();
    if (space == 0) return 0;
    u64* pml4 = (u64*)P2V(space);
    // Dolna połowa (wpisy 0-255): pusta. Program zaczyna z czystą kartą.
    for (int i = 0; i < ENTRIES / 2; i++) pml4[i] = 0;
    // Górna połowa (wpisy 256-511): kopia wpisów jądra. Kopiujemy WPISY, nie tablice -
    // obie tablice PML4 wskazują od teraz te same tablice niższych poziomów.
    for (int i = ENTRIES / 2; i < ENTRIES; i++) pml4[i] = kernel_pml4[i];
    return space;
}

// Zwalnia wszystko, co wisi pod tablicą danego poziomu (4, 3, 2 albo 1), i samą tablicę.
// Cztery poziomy to cztery zagnieżdżone pętle - albo jedna funkcja, która woła samą siebie.
static unsigned int release_table(uptr table_frame, int level) {
    u64* table = (u64*)P2V(table_frame);
    unsigned int released = 0;
    int limit = (level == 4) ? ENTRIES / 2 : ENTRIES;       // Na poziomie 4 tylko dolna połowa: górna należy do jądra
    for (int i = 0; i < limit; i++) {
        if (!(table[i] & PAGE_PRESENT)) continue;
        uptr frame = table[i] & PAGE_ADDRESS_MASK;
        if (level == 1) {
            pmm_free_frame(frame);                           // Strona programu
            released++;
        } else {
            released += release_table(frame, level - 1);     // Tablica niższego poziomu z całą zawartością
        }
    }
    pmm_free_frame(table_frame);
    return released + 1;
}

unsigned int vmm_destroy_address_space(uptr space) {
    return release_table(space, 4);
}

// Adres FIZYCZNY tablicy PML4 jądra (potrzebny budzonym procesorom: wpiszą go do swojego CR3)
uptr vmm_kernel_directory() { return kernel_space; }

void vmm_switch_to(uptr space) {
    if (space == 0) space = kernel_space;
    // Zapis do CR3 czyści cały notes TLB, a to kosztuje - nie robimy tego bez potrzeby
    if (read_cr3() != space) {
        __asm__ volatile("mov %0, %%cr3" : : "r" (space));
    }
}

// REJESTRY URZĄDZEŃ MAPOWANE W PAMIĘCI (MMIO)
// Przydzielamy im kolejne strony z obszaru DEVICE_BASE. Adresów nigdy nie zwalniamy.
static uptr device_next = DEVICE_BASE;

uptr vmm_map_device(uptr physical_address, unsigned int size) {
    uptr offset = physical_address & 0xFFF;                 // Rejestry nie muszą zaczynać się na granicy strony
    uptr pages = (offset + size + PAGE_SIZE - 1) / PAGE_SIZE;
    if (device_next + pages * PAGE_SIZE > DEVICE_BASE + DEVICE_BYTES) return 0;
    uptr virtual_address = device_next;
    for (uptr i = 0; i < pages; i++) {
        vmm_map(device_next, (physical_address & ~(uptr)0xFFF) + i * PAGE_SIZE, PAGE_WRITABLE);
        device_next += PAGE_SIZE;
    }
    return virtual_address + offset;
}

// ROZBIÓR ADRESU (rozkaz "strona ADRES")
// Idziemy tą samą drogą co procesor i po drodze wypisujemy każdy wpis, przez który przechodzimy.
static void explain_flags(u64 entry, char* text) {
    text[0] = (entry & PAGE_WRITABLE) ? 'Z' : '-';      // Zapis
    text[1] = (entry & PAGE_USER) ? 'U' : '-';          // Użytkownik
    text[2] = (entry & PAGE_HUGE) ? 'D' : '-';          // Duża strona
    text[3] = (entry & PAGE_NX_BIT) ? '-' : 'X';        // Wykonywanie (brak zakazu)
    text[4] = 0;
}

void vmm_explain(uptr virtual_address) {
    kprintf("[%u] Rozbiór adresu %p:\n", global_ticks, (void*)virtual_address);
    // Adres KANONICZNY ma bity 48-63 równe bitowi 47. Innych procesor w ogóle nie tłumaczy.
    uptr top = virtual_address >> 47;
    if (top != 0 && top != 0x1FFFF) {
        kprintf("      adres NIEKANONICZNY (bity 47-63 nie są jednakowe) - procesor zgłosi wyjątek nr 13\n");
        return;
    }
    kprintf("      numery wpisów: PML4[%lu], PDPT[%lu], PD[%lu], PT[%lu], przesunięcie 0x%03lx\n",
            PML4_INDEX(virtual_address), PDPT_INDEX(virtual_address), PD_INDEX(virtual_address),
            PT_INDEX(virtual_address), PAGE_OFFSET(virtual_address));
    static const char* names[4] = { "PML4", "PDPT", "PD  ", "PT  " };
    unsigned long indexes[4] = { PML4_INDEX(virtual_address), PDPT_INDEX(virtual_address),
                                 PD_INDEX(virtual_address), PT_INDEX(virtual_address) };
    uptr table_frame = read_cr3();
    for (int level = 0; level < 4; level++) {
        u64 entry = ((u64*)P2V(table_frame))[indexes[level]];
        if (!(entry & PAGE_PRESENT)) {
            kprintf("      %s w ramce %p, wpis %3lu: PUSTY - pod tym adresem nic nie ma\n", names[level], (void*)table_frame, indexes[level]);
            return;
        }
        char flags[5];
        explain_flags(entry, flags);
        kprintf("      %s w ramce %p, wpis %3lu: %p  [%s]\n", names[level], (void*)table_frame, indexes[level], (void*)entry, flags);
        if (entry & PAGE_HUGE) {
            uptr physical = (entry & PAGE_ADDRESS_MASK & ~(HUGE_PAGE_SIZE - 1)) | (virtual_address & (HUGE_PAGE_SIZE - 1));
            kprintf("      duża strona 2 MB: droga kończy się poziom wcześniej; adres fizyczny %p\n", (void*)physical);
            return;
        }
        table_frame = entry & PAGE_ADDRESS_MASK;
    }
    kprintf("      adres fizyczny %p\n", (void*)(table_frame | PAGE_OFFSET(virtual_address)));
}

// POKAZ "DWA ADRESY"
// Bierzemy jedną ramkę i podpinamy ją pod dwa różne adresy wirtualne.
// Zapis przez pierwszy adres widać natychmiast przez drugi - bo to ta sama pamięć.
#define DEMO_ADDRESS_A (DEMO_BASE + 0x40000000ul)
#define DEMO_ADDRESS_B (DEMO_BASE + 0x7FFFFFF000ul)

void vmm_test_two_addresses() {
    uptr frame = pmm_alloc_frame();
    if (frame == 0) return;
    kprintf("[%u] Pokaz dwóch adresów: ramka fizyczna %p\n", global_ticks, (void*)frame);
    vmm_map(DEMO_ADDRESS_A, frame, PAGE_WRITABLE);
    vmm_map(DEMO_ADDRESS_B, frame, PAGE_WRITABLE);

    uptr addresses[2] = { DEMO_ADDRESS_A + 0x123, DEMO_ADDRESS_B + 0x123 };
    for (int i = 0; i < 2; i++) {
        uptr physical = 0;
        vmm_translate(addresses[i], &physical);
        kprintf("      adres wirtualny %p = PML4[%lu], PDPT[%lu], PD[%lu], PT[%lu], przesunięcie 0x%03lx  ->  adres fizyczny %p\n",
                (void*)addresses[i], PML4_INDEX(addresses[i]), PDPT_INDEX(addresses[i]), PD_INDEX(addresses[i]),
                PT_INDEX(addresses[i]), PAGE_OFFSET(addresses[i]), (void*)physical);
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
    uptr physical;
    if (vmm_translate(DEMO_ADDRESS_A, &physical)) ok = 0;
    kprintf("[%u] Pokaz dwóch adresów: %s\n", global_ticks, ok ? "ZALICZONY" : "BŁĄD!");
}
