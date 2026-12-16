// --- PLIK: src/gdt.c ---
// Dwa Stany w 64 bitach: tablica GDT i struktura TSS
//
// W trybie długim segmentacja jest niemal wyłączona: procesor ignoruje bazę i limit segmentów
// kodu i danych (wszystkie zaczynają się od zera i obejmują całą pamięć). Z wpisu GDT zostały
// tylko prawa: pierścień (DPL), "kod czy dane" oraz bit L - "ten kod jest 64-bitowy".
// TSS też schudła: nie ma w niej już rejestrów zadania, są wyłącznie adresy stosów.

#include "kprintf.h"
#include "gdt.h"
#include "cpu.h"

// Zwykły wpis GDT: 8 bajtów, układ ten sam co w 32 bitach
struct gdt_entry {
    unsigned short limit_low;
    unsigned short base_low;
    unsigned char base_middle;
    unsigned char access;           // Obecność, pierścień (DPL), rodzaj segmentu
    unsigned char granularity;      // Flagi: bit 5 (0x20) = L, czyli "kod 64-bitowy"
    unsigned char base_high;
} __attribute__((packed));

struct gdt_pointer {
    unsigned short limit;
    u64 base;                       // Adres tablicy ma teraz 8 bajtów
} __attribute__((packed));

// TSS w trybie długim: 104 bajty. Stos jądra dla wejść z pierścienia 3 (rsp0) oraz siedem
// "stosów awaryjnych" (IST), na które procesor może przesiąść się przy wybranych przerwaniach
// BEZ WZGLĘDU na to, w którym pierścieniu pracował.
struct tss {
    unsigned int reserved0;
    u64 rsp0;                       // Wierzchołek stosu jądra dla bieżącego wątku
    u64 rsp1, rsp2;                 // Stosy pierścieni 1 i 2 - nie korzystamy
    u64 reserved1;
    u64 ist[7];                     // Stosy awaryjne nr 1-7
    u64 reserved2;
    unsigned short reserved3;
    unsigned short iomap_base;      // Gdzie zaczyna się mapa dozwolonych portów (u nas: nigdzie)
} __attribute__((packed));

_Static_assert(sizeof(struct tss) == 104, "TSS trybu długiego ma 104 bajty");

// 5 zwykłych wpisów + TSS dla każdego procesora. Wpis TSS zawiera pełny 64-bitowy adres,
// więc nie mieści się w 8 bajtach: zajmuje DWA kolejne miejsca w tablicy.
static struct gdt_entry gdt[5 + 2 * MAX_CPUS];
static struct gdt_pointer gdt_ptr;
static struct tss tss[MAX_CPUS];

// Stos awaryjny dla wyjątku nr 8 ("podwójny błąd"). Podwójny błąd zdarza się zwykle wtedy,
// gdy zepsuty jest właśnie stos - na zepsutym stosie nie dałoby się nawet wypisać raportu.
#define EMERGENCY_STACK_SIZE 4096
static unsigned char emergency_stack[MAX_CPUS][EMERGENCY_STACK_SIZE] __attribute__((aligned(16)));

static void set_entry(int n, unsigned char access, unsigned char flags) {
    gdt[n].limit_low = 0;
    gdt[n].base_low = 0;
    gdt[n].base_middle = 0;
    gdt[n].access = access;
    gdt[n].granularity = flags;
    gdt[n].base_high = 0;
}

// Wpis TSS: 16 bajtów. Pierwsze 8 wygląda jak zwykły wpis (z dolnymi 32 bitami adresu),
// w następnych 8 leżą górne 32 bity adresu i zera.
static void set_tss_entry(int n, u64 base, unsigned int limit) {
    gdt[n].limit_low = limit & 0xFFFF;
    gdt[n].base_low = base & 0xFFFF;
    gdt[n].base_middle = (base >> 16) & 0xFF;
    gdt[n].access = 0x89;                       // Obecny, typ 9 = "dostępna 64-bitowa TSS"
    gdt[n].granularity = (limit >> 16) & 0x0F;
    gdt[n].base_high = (base >> 24) & 0xFF;
    unsigned int* upper = (unsigned int*)&gdt[n + 1];
    upper[0] = (unsigned int)(base >> 32);
    upper[1] = 0;
}

static void load_gdt_and_segments(void) {
    __asm__ volatile("lgdt (%0)" : : "r" (&gdt_ptr));
    // Rejestru CS nie da się wpisać wprost. W 32 bitach używaliśmy dalekiego skoku; w trybie
    // 64-bitowym daleki skok pod stały adres nie istnieje, więc robimy "daleki powrót":
    // odkładamy na stos nowy CS i adres, a rozkaz lretq zdejmuje oba naraz.
    __asm__ volatile(
        "pushq $0x08\n"
        "leaq 1f(%%rip), %%rax\n"
        "pushq %%rax\n"
        "lretq\n"
        "1:\n"
        "mov $0x10, %%ax\n"
        "mov %%ax, %%ds\n mov %%ax, %%es\n mov %%ax, %%fs\n mov %%ax, %%gs\n mov %%ax, %%ss\n"
        : : : "rax", "memory");
}

void gdt_init() {
    // Bajt "access":  1 (obecny)  DPL (2 bity)  1 (kod/dane)  typ (4 bity)
    //   0x9A = kod, pierścień 0     0xFA = kod, pierścień 3
    //   0x92 = dane, pierścień 0    0xF2 = dane, pierścień 3
    // Kolejność "dane użytkownika PRZED kodem użytkownika" jest odwrotna niż w tomie 2.
    // Wymusza ją rozkaz sysret, którego użyjemy w następnym etapie: sam wylicza oba selektory
    // z jednej liczby i zakłada właśnie taki układ.
    set_entry(0, 0, 0);                     // Wpis pusty (obowiązkowy)
    set_entry(1, 0x9A, 0x20);               // 0x08: kod jądra, 64-bitowy (bit L)
    set_entry(2, 0x92, 0x00);               // 0x10: dane jądra
    set_entry(3, 0xF2, 0x00);               // 0x18: dane użytkownika
    set_entry(4, 0xFA, 0x20);               // 0x20: kod użytkownika, 64-bitowy

    // Od 0x28: TSS, po jednej na każdy możliwy procesor (0x28, 0x38, 0x48... - co 16 bajtów)
    for (int cpu = 0; cpu < MAX_CPUS; cpu++) {
        set_tss_entry(5 + 2 * cpu, (u64)&tss[cpu], sizeof(struct tss) - 1);
        tss[cpu].rsp0 = 0;                          // Ustawi planista przy pierwszym przełączeniu
        tss[cpu].ist[0] = (u64)&emergency_stack[cpu][EMERGENCY_STACK_SIZE];     // IST nr 1
        tss[cpu].iomap_base = sizeof(struct tss);   // Mapa portów "za końcem" = żaden port nie jest dozwolony
    }

    gdt_ptr.limit = sizeof(gdt) - 1;
    gdt_ptr.base = (u64)&gdt;
    load_gdt_and_segments();

    // Rozkaz ltr ("load task register") mówi procesorowi, który wpis GDT opisuje TSS
    __asm__ volatile("ltr %%ax" : : "a" ((unsigned short)TSS_SELECTOR));

    kprintf("GDT: %d miejsc (kod i dane jądra, dane i kod użytkownika, %d x TSS po 16 bajtów), rejestr zadania = 0x%02x\n",
            5 + 2 * MAX_CPUS, MAX_CPUS, TSS_SELECTOR);
}

// Ładuje tablicę GDT jądra i WŁASNĄ TSS na procesorze, który to woła
void gdt_load(int cpu) {
    load_gdt_and_segments();
    __asm__ volatile("ltr %%ax" : : "a" ((unsigned short)(TSS_SELECTOR + cpu * 16)));
}

void tss_set_kernel_stack(int cpu, uptr stack_top) {
    tss[cpu].rsp0 = stack_top;
}
