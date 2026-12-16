// --- PLIK: include/screen.h ---
#ifndef SCREEN_H_INCLUDED
#define SCREEN_H_INCLUDED

#define SCREEN_W 1024
#define SCREEN_H 768
#define BYTES_PER_PIXEL 3

extern volatile unsigned char *vram;   // Prawdziwa pamięć wideo (LFB)
extern unsigned char *backbuffer;      // Ukryty brudnopis w RAM
extern int screen_bytes;               // Rozmiar jednej klatki w bajtach

void memory_copy(unsigned char* source, unsigned char* dest, int n_bytes);
void draw_symbol(int pos_x, int pos_y, unsigned char* bitmap, int r, int g, int b);
void fill_rect(int x, int y, int w, int h, int r, int g, int b);
void clear_backbuffer();
void swap_buffers();

#endif
