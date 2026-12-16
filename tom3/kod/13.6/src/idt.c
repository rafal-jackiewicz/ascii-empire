// --- PLIK: src/idt.c ---
// Tablica przerwań IDT

#include "io.h"
#include "idt.h"

// Rezerwujemy pamięć na 256 wpisów w naszej Książce Procedur
struct idt_entry idt[256];
struct idt_ptr idt_reg;


// Funkcja zapisująca adres funkcji obsługi pod konkretną pozycją (n) w IDT
void set_idt_gate(int n, uptr handler) {
    idt[n].base_lo = handler & 0xFFFF;
    idt[n].sel = 0x08;      // Segment kodu jądra z naszej GDT
    idt[n].ist = 0;
    idt[n].flags = 0x8E;    // 1 (obecny), 00 (pierścień 0), 0, 1110 (brama przerwania)
    idt[n].base_mid = (handler >> 16) & 0xFFFF;
    idt[n].base_hi = (unsigned int)(handler >> 32);
    idt[n].reserved = 0;
}

// Brama, którą wolno otworzyć z pierścienia 3. Różni się jednym polem: DPL = 3.
// Procesor porównuje DPL bramy z pierścieniem programu przy rozkazie "int N".
void set_idt_gate_user(int n, uptr handler) {
    set_idt_gate(n, handler);
    idt[n].flags = 0xEE;    // 1 (obecny), 11 (pierścień 3 może ją wywołać), 0, 1110 (brama przerwania)
}

// Przerwanie n będzie obsługiwane na stosie awaryjnym o podanym numerze (pole IST w TSS)
void set_idt_gate_ist(int n, int ist) {
    idt[n].ist = (unsigned char)ist;
}

// TESTOWE PRZERWANIE NR 50
// Pamiątka z rozdziału 4.1. Zostawiamy pustą procedurę - przerwania już nie rysują po ekranie.
void isr50_handler_c() {
}
