// --- PLIK: src/idt.c ---
// Tablica przerwań IDT

#include "io.h"
#include "idt.h"

// Rezerwujemy pamięć na 256 wpisów w naszej Książce Procedur
struct idt_entry idt[256];
struct idt_ptr idt_reg;


// Funkcja zapisująca adres funkcji obsługi pod konkretną pozycją (n) w IDT
void set_idt_gate(int n, unsigned int handler) {
    idt[n].base_lo = handler & 0xFFFF;
    idt[n].sel = 0x08;      // 0x08 to zadeklarowany przez nas w GDT segment Kodu!
    idt[n].always0 = 0;
    idt[n].flags = 0x8E;    // 1 (obecny), 00 (Ring 0 - jądro), 0, 1110 (brama przerwania 32-bit)
    idt[n].base_hi = (handler >> 16) & 0xFFFF;
}

// TESTOWE PRZERWANIE NR 50
// Pamiątka z rozdziału 4.1. Zostawiamy pustą procedurę - przerwania już nie rysują po ekranie.
void isr50_handler_c() {
}
