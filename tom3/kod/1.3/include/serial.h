// --- PLIK: include/serial.h ---
#ifndef SERIAL_H_INCLUDED
#define SERIAL_H_INCLUDED

int serial_init();           // 1 = port COM1 działa
void serial_putc(char c);    // Wysyła jeden znak

#endif
