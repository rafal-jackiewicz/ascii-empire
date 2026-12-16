// --- PLIK: src/gdt.c ---
// Dwa Stany: nowa tablica GDT (jądro + użytkownik) i struktura TSS

#include "kprintf.h"
#include "gdt.h"

// Jeden wpis GDT: 8 bajtów. Baza i limit są pocięte na kawałki - pamiątka po procesorze 80286.
struct gdt_entry {
    unsigned short limit_low;       // Limit, bity 0-15
    unsigned short base_low;        // Baza, bity 0-15
    unsigned char base_middle;      // Baza, bity 16-23
    unsigned char access;           // Obecność, poziom uprzywilejowania (DPL), rodzaj segmentu
    unsigned char granularity;      // Limit, bity 16-19 + flagi (strony 4 KB, tryb 32-bitowy)
    unsigned char base_high;        // Baza, bity 24-31
} __attribute__((packed));

struct gdt_pointer {
    unsigned short limit;
    unsigned int base;
} __attribute__((packed));

// TSS (Task State Segment). Procesor potrafi w niej trzymać cały stan zadania, ale my
// - jak wszystkie współczesne systemy - używamy tylko dwóch pól: ss0 i esp0.
// To stamtąd procesor bierze stos, gdy przerwanie zastaje go w pierścieniu 3.
struct tss {
    unsigned int previous_task;
    unsigned int esp0;              // Wierzchołek stosu jądra dla bieżącego wątku
    unsigned int ss0;               // Segment stosu jądra
    unsigned int unused[22];        // Stosy pierścieni 1 i 2, rejestry, LDT - nie korzystamy
    unsigned short trap;
    unsigned short iomap_base;      // Gdzie zaczyna się mapa dozwolonych portów (u nas: nigdzie)
} __attribute__((packed));

static struct gdt_entry gdt[6];
static struct gdt_pointer gdt_ptr;
static struct tss tss;

static void set_entry(int n, unsigned int base, unsigned int limit, unsigned char access, unsigned char flags) {
    gdt[n].limit_low = limit & 0xFFFF;
    gdt[n].base_low = base & 0xFFFF;
    gdt[n].base_middle = (base >> 16) & 0xFF;
    gdt[n].access = access;
    gdt[n].granularity = ((limit >> 16) & 0x0F) | (flags & 0xF0);
    gdt[n].base_high = (base >> 24) & 0xFF;
}

void gdt_init() {
    // Bajt "access":  1 (obecny)  DPL (2 bity)  1 (kod/dane)  typ (4 bity)
    //   0x9A = 1 00 1 1010: kod,  pierścień 0        0xFA = 1 11 1 1010: kod,  pierścień 3
    //   0x92 = 1 00 1 0010: dane, pierścień 0        0xF2 = 1 11 1 0010: dane, pierścień 3
    // Jedyna różnica między segmentami jądra i użytkownika to dwa bity DPL.
    set_entry(0, 0, 0, 0, 0);                   // Wpis pusty (obowiązkowy)
    set_entry(1, 0, 0xFFFFF, 0x9A, 0xC0);       // 0x08: kod jądra
    set_entry(2, 0, 0xFFFFF, 0x92, 0xC0);       // 0x10: dane jądra
    set_entry(3, 0, 0xFFFFF, 0xFA, 0xC0);       // 0x18: kod użytkownika
    set_entry(4, 0, 0xFFFFF, 0xF2, 0xC0);       // 0x20: dane użytkownika
    // 0x28: TSS. Typ 0x89 = "dostępny 32-bitowy TSS"; limit liczony w bajtach (flagi = 0).
    set_entry(5, (unsigned int)&tss, sizeof(tss) - 1, 0x89, 0x00);

    tss.ss0 = KERNEL_DATA_SELECTOR;
    tss.esp0 = 0;                               // Ustawi planista przy pierwszym przełączeniu
    tss.iomap_base = sizeof(tss);               // Mapa portów "za końcem" = żaden port nie jest dozwolony

    gdt_ptr.limit = sizeof(gdt) - 1;
    gdt_ptr.base = (unsigned int)&gdt;
    __asm__ volatile("lgdt (%0)" : : "r" (&gdt_ptr));

    // Rejestry segmentowe pamiętają stare wpisy - trzeba je przeładować.
    // Rejestru CS nie da się wpisać wprost: zmienia go dopiero daleki skok.
    __asm__ volatile(
        "ljmp $0x08, $1f\n"
        "1:\n"
        "mov $0x10, %%ax\n"
        "mov %%ax, %%ds\n mov %%ax, %%es\n mov %%ax, %%fs\n mov %%ax, %%gs\n mov %%ax, %%ss\n"
        : : : "eax");

    // Rozkaz ltr ("load task register") mówi procesorowi, który wpis GDT opisuje TSS
    __asm__ volatile("ltr %%ax" : : "a" ((unsigned short)TSS_SELECTOR));

    kprintf("GDT: 6 wpisów (kod i dane jądra, kod i dane użytkownika, TSS), rejestr zadania = 0x%02x\n", TSS_SELECTOR);
}

// Ładuje tablicę GDT jądra na procesorze, który to woła (każdy procesor ma własny rejestr GDTR)
void gdt_load() {
    __asm__ volatile("lgdt (%0)" : : "r" (&gdt_ptr));
}

void tss_set_kernel_stack(unsigned int stack_top) {
    tss.esp0 = stack_top;
}
