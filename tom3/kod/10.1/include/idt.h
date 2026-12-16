// --- PLIK: include/idt.h ---
#ifndef IDT_H_INCLUDED
#define IDT_H_INCLUDED
#include "types.h"

// Wpis (deskryptor) w tablicy IDT
struct idt_entry {
    unsigned short base_lo; // Niższe 16 bitów adresu procedury
    unsigned short sel;     // Segment kodu (0x08)
    unsigned char always0;  // Zawsze zero
    unsigned char flags;    // Flagi (0x8E = brama przerwania 32-bit, poziom jądra)
    unsigned short base_hi; // Wyższe 16 bitów adresu procedury
} __attribute__((packed));

struct idt_ptr {
    unsigned short limit;   // Rozmiar tablicy minus 1
    unsigned int base;      // Adres tablicy
} __attribute__((packed));

extern struct idt_entry idt[256];
extern struct idt_ptr idt_reg;

void set_idt_gate(int n, uptr handler);
void set_idt_gate_user(int n, uptr handler);     // Brama dostępna z pierścienia 3

// "Łapacze" z pliku interrupts.asm
extern void isr32();
extern void isr33();
extern void isr44();
extern void isr50();

#endif
