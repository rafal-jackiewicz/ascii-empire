// --- PLIK: src/timer.c ---
// Zegar PIT i funkcja sleep

#include "io.h"
#include "timer.h"

// NASZA TABLICA Z KRESKAMI
// Słowo "volatile" jest tu krytyczne! Mówimy kompilatorowi: "Zważaj, ta zmienna
// może zostać zmieniona w każdej chwili przez niewidzialne przerwanie sprzętowe w tle!"
volatile unsigned int global_ticks = 0;

// REAKCJA NA DZWONEK ZEGARA
void timer_handler_c() {
    global_ticks++; // Tyk! Stawiamy kreskę.

    // BARDZO WAŻNE: Po każdym odebranym przerwaniu sprzętowym musimy wysłać
    // do Recepcjonistki (PIC) komunikat: "Zrozumiałem, sprawa załatwiona".
    // Robimy to wysyłając sygnał EOI (End of Interrupt - wartość 0x20) na port 0x20.
    // Bez tego PIC zablokuje wszystkie kolejne dzwonki na wieki!
    port_byte_out(0x20, 0x20);
}

// INICJALIZACJA WIEŻY ZEGAROWEJ
void init_timer(int hz) {
    int divisor = 1193180 / hz; // Wyliczamy, jak bardzo spowolnić kwarc

    // Wysyłamy komendę 0x36 na port kontrolny 0x43. Oznacza to:
    // "Ustaw kanał 0, tryb powtarzalny, i przygotuj się na przyjęcie dzielnika w dwóch kawałkach"
    port_byte_out(0x43, 0x36);

    // Rozbijamy nasz dzielnik (11931) na dwa jednobajtowe pakiety i wysyłamy na port 0x40.
    // Najpierw młodsze 8 bitów (LOW), potem starsze 8 bitów (HIGH).
    port_byte_out(0x40, divisor & 0xFF);
    port_byte_out(0x40, (divisor >> 8) & 0xFF);
}

// POTĘŻNA FUNKCJA SYSTEMOWA: SLEEP
void sleep(int ticks) {
    // Obliczamy, przy ilu kreskach na tablicy nasza drzemka się zakończy
    unsigned int end_ticks = global_ticks + ticks;

    // Kręcimy się w kółko, dopóki zegar w tle nie doliczy do tego momentu
    while(global_ticks < end_ticks) {
        // Niczego nie blokujemy, przerwania nadal działają!
    }
}
