// --- PLIK: kernel.c ---
#include "font.h"

// ZŁOTA FUNKCJA I/O: Rozmowa ze sprzętem
// Używamy wstawki (inline assembly), by procesor x86 wysłał 'data' do skrzynki 'port'
static inline void port_byte_out(unsigned short port, unsigned char data) {
    __asm__ volatile("out %%al, %%dx" : : "a" (data), "d" (port));
}

// STRUKTURY DANYCH DLA IDT
// Wpis (deskryptor) w książce IDT - to bardzo specyficzny format narzucony przez Intela
struct idt_entry {
    unsigned short base_lo; // Niższe 16 bitów adresu funkcji
    unsigned short sel;     // Segment kodu (u nas to 0x08, bo tak ustawiliśmy w GDT)
    unsigned char always0;  // Ten bajt zawsze musi być zerem
    unsigned char flags;    // Flagi (kto ma prawo dzwonić)
    unsigned short base_hi; // Wyższe 16 bitów adresu funkcji
} __attribute__((packed));  // Zabraniamy kompilatorowi dodawać ukryte "odstępy" do struktury

struct idt_ptr {
    unsigned short limit;   // Rozmiar całej książki telefonicznej IDT
    unsigned int base;      // Jej adres początkowy w pamięci
} __attribute__((packed));

// Rezerwujemy pamięć na 256 wpisów w naszej Książce Procedur
struct idt_entry idt[256];
struct idt_ptr idt_reg;

// Pamiętasz EXTERN z asemblera? Tu deklarujemy punkt wejścia z pliku interrupts.asm.
extern void isr50();

// Funkcja zapisująca adres funkcji obsługi pod konkretną pozycją (n) w IDT
void set_idt_gate(int n, unsigned int handler) {
    idt[n].base_lo = handler & 0xFFFF;
    idt[n].sel = 0x08;      // 0x08 to zadeklarowany przez nas w GDT segment Kodu!
    idt[n].always0 = 0;
    idt[n].flags = 0x8E;    // 1 (obecny), 00 (Ring 0 - jądro), 0, 1110 (brama przerwania 32-bit)
    idt[n].base_hi = (handler >> 16) & 0xFFFF;
}

// EKRAN I RYSOWANIE (bez zmian względem rozdziału 3.2)
int width = 1024;
int height = 768;
int bytes_per_pixel = 3;
volatile unsigned char *vram; // Wskaźnik na pamięć ekranu

void draw_symbol(int pos_x, int pos_y, unsigned char* bitmap, int r, int g, int b) {
    for (int row = 0; row < 16; row++) {
        unsigned char row_data = bitmap[row];
        for (int col = 0; col < 8; col++) {
            if (row_data & (128 >> col)) {
                int pixel_x = pos_x + col;
                int pixel_y = pos_y + row;
                int offset = (pixel_y * width + pixel_x) * bytes_per_pixel;
                vram[offset]     = b; // Niebieski
                vram[offset + 1] = g; // Zielony
                vram[offset + 2] = r; // Czerwony
            }
        }
    }
}

// LOGIKA NASZEGO TESTOWEGO PRZERWANIA W JĘZYKU C
// Gdy wywołamy przerwanie nr 50, procesor wyląduje dokładnie w tym miejscu!
void isr50_handler_c() {
    // Rysujemy czerwone "S" w lewym górnym rogu ekranu, żebyśmy wiedzieli, że przerwanie zadziałało!
    draw_symbol(10, 10, font_S, 255, 0, 0);
}

void main() {
    // --- Ekran: LFB, Ocean, Osadnik i Miasto (bez zmian względem rozdziału 3.2) ---
    unsigned int *lfb_pointer_address = (unsigned int *)0x5000;
    vram = (volatile unsigned char *)(*lfb_pointer_address);

    for (int y = 0; y < height; y++) {
        for (int x = 0; x < width; x++) {
            int offset = (y * width + x) * bytes_per_pixel;
            vram[offset]     = 200;  // Blue
            vram[offset + 1] = 50;   // Green
            vram[offset + 2] = 0;    // Red
        }
    }
    draw_symbol(500, 300, font_S, 255, 255, 0);
    draw_symbol(520, 300, font_City, 255, 255, 255);

    // --- REPROGRAMOWANIE PIC (RECEPCJONISTKI) ---
    port_byte_out(0x20, 0x11); // Inicjalizacja Master PIC
    port_byte_out(0xA0, 0x11); // Inicjalizacja Slave PIC
    port_byte_out(0x21, 0x20); // Remap Master PIC na przerwania od 32 (0x20)
    port_byte_out(0xA1, 0x28); // Remap Slave PIC na przerwania od 40 (0x28)
    port_byte_out(0x21, 0x04); // Kaskadowanie
    port_byte_out(0xA1, 0x02);
    port_byte_out(0x21, 0x01); // Tryb 8086
    port_byte_out(0xA1, 0x01);
    // Maska przerwań: bit = 1 oznacza "ten dzwonek jest WYCISZONY".
    // Na razie wyciszamy wszystkie 16 linii - nie mamy jeszcze dla nich żadnych
    // procedur w IDT. Będziemy je odblokowywać pojedynczo w kolejnych rozdziałach.
    port_byte_out(0x21, 0xFF); // Master: wszystkie linie IRQ0-7 wyciszone
    port_byte_out(0xA1, 0xFF); // Slave:  wszystkie linie IRQ8-15 wyciszone

    // --- BUDOWA KSIĄŻKI TELEFONICZNEJ (IDT) ---
    idt_reg.base = (unsigned int) &idt;
    idt_reg.limit = 256 * sizeof(struct idt_entry) - 1;

    // Przypisujemy nasz asemblerowy uchwyt "isr50" do przerwania nr 50
    set_idt_gate(50, (unsigned int)isr50);

    // Mówimy procesorowi: "Oto Twoja nowa książka procedur awaryjnych!"
    __asm__ volatile("lidt (%0)" : : "r" (&idt_reg));

    // --- SYGNALIZACJA TESTOWA ---
    // Sztucznie i z premedytacją wołamy alarm nr 50. Zobaczymy, czy system nerwowy reaguje!
    __asm__ volatile("int $50");

    while(1) {}
}
