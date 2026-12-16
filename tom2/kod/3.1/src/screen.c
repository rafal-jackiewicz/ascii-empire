// --- PLIK: src/screen.c ---
// Ekran: podwójne buforowanie i rysowanie symboli

#include "screen.h"

volatile unsigned char *vram;       // Wskaźnik na prawdziwą kartę wideo (LFB)
unsigned char *backbuffer;          // Ukryty brudnopis przydzielony przez malloc
int screen_bytes = SCREEN_W * SCREEN_H * BYTES_PER_PIXEL;

// SYSTEM KOPIOWANIA PAMIĘCI (MEMCPY)
// Kopiuje n_bytes bajtów z 'source' do 'dest'. Rozkaz procesora "rep movsl" przenosi
// za jednym zamachem całe 32-bitowe słowa (4 bajty), a "rep movsb" dobiera resztę (0-3 bajty).
void memory_copy(unsigned char* source, unsigned char* dest, int n_bytes) {
    int words = n_bytes / 4;
    int rest  = n_bytes % 4;
    __asm__ volatile("cld; rep movsl" : "+S" (source), "+D" (dest), "+c" (words) : : "memory");
    __asm__ volatile("rep movsb"      : "+S" (source), "+D" (dest), "+c" (rest)  : : "memory");
}

// Funkcja rysująca - NIE tyka już vram, rysuje po ukrytym 'backbufferze'
void draw_symbol(int pos_x, int pos_y, unsigned char* bitmap, int r, int g, int b) {
    for (int row = 0; row < 16; row++) {
        unsigned char row_data = bitmap[row];
        for (int col = 0; col < 8; col++) {
            if (row_data & (128 >> col)) {
                int pixel_x = pos_x + col;
                int pixel_y = pos_y + row;

                // Zabezpieczenie: nie rysujemy poza brudnopisem
                if (pixel_x >= 0 && pixel_x < SCREEN_W && pixel_y >= 0 && pixel_y < SCREEN_H) {
                    int offset = (pixel_y * SCREEN_W + pixel_x) * BYTES_PER_PIXEL;
                    backbuffer[offset]     = b;
                    backbuffer[offset + 1] = g;
                    backbuffer[offset + 2] = r;
                }
            }
        }
    }
}

// Szybkie czyszczenie Backbuffera (malowanie na jednolity ocean)
void clear_backbuffer() {
    for (int i = 0; i < screen_bytes; i += 3) {
        backbuffer[i]     = 200; // B
        backbuffer[i + 1] = 50;  // G
        backbuffer[i + 2] = 0;   // R
    }
}

// Magiczna funkcja odsłaniająca kurtynę na sam koniec!
void swap_buffers() {
    memory_copy(backbuffer, (unsigned char*)vram, screen_bytes);
}

// Wypełnia prostokąt w Backbufferze jednolitym kolorem
void fill_rect(int x, int y, int w, int h, int r, int g, int b) {
    for (int py = y; py < y + h; py++) {
        for (int px = x; px < x + w; px++) {
            if (px >= 0 && px < SCREEN_W && py >= 0 && py < SCREEN_H) {
                int offset = (py * SCREEN_W + px) * BYTES_PER_PIXEL;
                backbuffer[offset]     = b;
                backbuffer[offset + 1] = g;
                backbuffer[offset + 2] = r;
            }
        }
    }
}

// Nasz kontynent ma kształt odwróconej litery "L": długi pas na północy
