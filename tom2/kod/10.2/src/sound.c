// --- PLIK: src/sound.c ---
// PC Speaker

#include "io.h"
#include "timer.h"
#include "sound.h"

// FUNKCJE DŹWIĘKOWE
// Włączanie dźwięku o podanej częstotliwości
void play_sound(unsigned int frequency) {
    // Wyliczamy dzielnik dla Kanału 2
    unsigned int divisor = 1193180 / frequency;

    // Konfigurujemy Kanał 2 układu PIT (0xB6 = Kanał 2, fala prostokątna)
    port_byte_out(0x43, 0xB6);
    port_byte_out(0x42, (unsigned char)(divisor & 0xFF));        // Młodszy bajt
    port_byte_out(0x42, (unsigned char)((divisor >> 8) & 0xFF)); // Starszy bajt

    // Otwieramy dźwiękoszczelne drzwi (Port 0x61)
    unsigned char tmp = port_byte_in(0x61); // Zawsze najpierw CZYTAMY!
    if (tmp != (tmp | 3)) {                 // Jeśli bity 0 i 1 nie są jeszcze ustawione...
        port_byte_out(0x61, tmp | 3);       // ...to je ustawiamy (włączamy dźwięk)
    }
}

// Wyłączanie dźwięku
void stop_sound() {
    unsigned char tmp = port_byte_in(0x61); // Zawsze najpierw CZYTAMY!
    // Maskujemy (zerujemy) dwa najmłodsze bity używając 0xFC (binarnie 11111100)
    port_byte_out(0x61, tmp & 0xFC);
}

// DŹWIĘK W TLE: włącza ton i zapamiętuje, przy której kresce zegara trzeba go uciszyć.
// Pętla gry nie musi już zasypiać na czas dźwięku - woła tylko update_sound() co klatkę.
volatile int sound_active = 0;
unsigned int sound_stop_tick = 0;

void beep(unsigned int frequency, int ticks) {
    play_sound(frequency);
    sound_stop_tick = global_ticks + ticks;
    sound_active = 1;
}

void update_sound() {
    if (sound_active && global_ticks >= sound_stop_tick) {
        stop_sound();
        sound_active = 0;
    }
}
