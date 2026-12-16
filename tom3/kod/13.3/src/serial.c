// --- PLIK: src/serial.c ---
// Goniec z Wieściami: port szeregowy COM1 (układ UART 16550)

#include "io.h"
#include "serial.h"

#define COM1 0x3F8   // Adres bazowy pierwszego portu szeregowego

static int serial_ok = 0;

int serial_init() {
    port_byte_out(COM1 + 1, 0x00);  // Wyłączamy przerwania układu - będziemy tylko nadawać
    port_byte_out(COM1 + 3, 0x80);  // Bit DLAB: dwa pierwsze rejestry przyjmują teraz dzielnik prędkości
    port_byte_out(COM1 + 0, 0x03);  // Dzielnik = 3 (młodszy bajt): 115200 / 3 = 38400 bodów
    port_byte_out(COM1 + 1, 0x00);  //               (starszy bajt)
    port_byte_out(COM1 + 3, 0x03);  // Format znaku: 8 bitów danych, bez parzystości, 1 bit stopu ("8N1")
    port_byte_out(COM1 + 2, 0xC7);  // Włączamy i czyścimy kolejkę FIFO układu
    port_byte_out(COM1 + 4, 0x1E);  // Tryb pętli zwrotnej: układ sam do siebie - do testu

    // Test: wysłany bajt powinien natychmiast wrócić. Jeśli nie wraca, portu nie ma.
    port_byte_out(COM1 + 0, 0xAE);
    if (port_byte_in(COM1 + 0) != 0xAE) {
        serial_ok = 0;
        return 0;
    }

    port_byte_out(COM1 + 4, 0x0F);  // Normalny tryb pracy
    serial_ok = 1;
    return 1;
}

void serial_putc(char c) {
    if (!serial_ok) return;

    // Terminale oczekują pary "powrót karetki + nowa linia"
    if (c == '\n') serial_putc('\r');

    // Czekamy, aż układ zgłosi pusty bufor nadawczy (bit 5 rejestru stanu linii).
    // Limit prób chroni nas przed zawieszeniem, gdyby port przestał odpowiadać.
    for (int i = 0; i < 100000; i++) {
        if (port_byte_in(COM1 + 5) & 0x20) break;
    }
    port_byte_out(COM1 + 0, (unsigned char)c);
}
