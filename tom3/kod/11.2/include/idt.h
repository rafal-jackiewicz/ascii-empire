// --- PLIK: include/idt.h ---
#ifndef IDT_H_INCLUDED
#define IDT_H_INCLUDED
#include "types.h"

// Wpis (deskryptor) w tablicy IDT. W trybie 64-bitowym ma 16 bajtów zamiast 8:
// adres procedury jest dwa razy dłuższy, a doszło pole z numerem stosu awaryjnego.
struct idt_entry {
    unsigned short base_lo;     // Adres procedury, bity 0-15
    unsigned short sel;         // Segment kodu (0x08)
    unsigned char ist;          // Numer stosu awaryjnego z TSS (1-7); 0 = zwykłe zasady
    unsigned char flags;        // Flagi (0x8E = brama przerwania, poziom jądra)
    unsigned short base_mid;    // Adres procedury, bity 16-31
    unsigned int base_hi;       // Adres procedury, bity 32-63
    unsigned int reserved;      // Zawsze zero
} __attribute__((packed));

struct idt_ptr {
    unsigned short limit;       // Rozmiar tablicy minus 1
    u64 base;                   // Adres tablicy
} __attribute__((packed));

extern struct idt_entry idt[256];
extern struct idt_ptr idt_reg;

void set_idt_gate(int n, uptr handler);
void set_idt_gate_user(int n, uptr handler);     // Brama dostępna z pierścienia 3
void set_idt_gate_ist(int n, int ist);           // Każe procesorowi obsługiwać przerwanie n na stosie awaryjnym nr ist

// "Łapacze" z pliku interrupts.asm
extern void isr32();
extern void isr33();
extern void isr44();
extern void isr50();

#endif
