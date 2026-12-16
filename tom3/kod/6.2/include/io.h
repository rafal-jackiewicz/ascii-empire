// --- PLIK: include/io.h ---
#ifndef IO_H_INCLUDED
#define IO_H_INCLUDED

// ZŁOTE FUNKCJE I/O: rozmowa ze sprzętem przez porty.
// "static inline" pozwala trzymać te maleńkie funkcje w pliku nagłówkowym:
// kompilator wkleja ich treść wprost w miejsce wywołania w każdym module.

// 1 bajt
static inline void port_byte_out(unsigned short port, unsigned char data) {
    __asm__ volatile("out %%al, %%dx" : : "a" (data), "d" (port));
}
static inline unsigned char port_byte_in(unsigned short port) {
    unsigned char result;
    __asm__ volatile("in %%dx, %%al" : "=a" (result) : "d" (port));
    return result;
}

// 2 bajty (słowo) - dysk ATA
static inline void port_word_out(unsigned short port, unsigned short data) {
    __asm__ volatile("out %%ax, %%dx" : : "a" (data), "d" (port));
}
static inline unsigned short port_word_in(unsigned short port) {
    unsigned short result;
    __asm__ volatile("in %%dx, %%ax" : "=a" (result) : "d" (port));
    return result;
}

// 4 bajty (podwójne słowo) - magistrala PCI, karta sieciowa
static inline void port_dword_out(unsigned short port, unsigned int data) {
    __asm__ volatile("out %%eax, %%dx" : : "a" (data), "d" (port));
}
static inline unsigned int port_dword_in(unsigned short port) {
    unsigned int result;
    __asm__ volatile("in %%dx, %%eax" : "=a" (result) : "d" (port));
    return result;
}

// Licznik cykli procesora (rozkaz RDTSC): 64-bitowa liczba rosnąca od włączenia komputera.
// Służy nam za bardzo dokładny stoper - zegar PIT tyka tylko 100 razy na sekundę.
static inline unsigned long long read_cycle_counter() {
    unsigned int low, high;
    __asm__ volatile("rdtsc" : "=a" (low), "=d" (high));
    return ((unsigned long long)high << 32) | low;
}

#endif
