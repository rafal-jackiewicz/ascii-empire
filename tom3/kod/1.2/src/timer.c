// --- PLIK: src/timer.c ---
// Zegar PIT i funkcja sleep

#include "io.h"
#include "timer.h"
#include "irqchip.h"
#include "task.h"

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
    irq_done(0);

    // Karuzela: planista rozlicza czas i - być może - przełącza wątek. Wołamy go PO
    // wysłaniu EOI: jeśli nastąpi przełączenie, do tej funkcji wrócimy dopiero za jakiś czas,
    // a Recepcjonistka nie może tyle czekać na potwierdzenie.
    task_tick();
}

// INICJALIZACJA WIEŻY ZEGAROWEJ
void init_timer(int hz) {
    int divisor = 1193180 / hz; // Wyliczamy, jak bardzo spowolnić kwarc

    // Rozkaz dla układu PIT (port 0x43): kanał 0, dzielnik w dwóch bajtach, TRYB 2 - "generator impulsów".
    // W tomach 1 i 2 był tu tryb 3 ("fala prostokątna", rozkaz 0x36). Dla układu PIC nie ma różnicy:
    // oba tryby dają jedno narastające zbocze na okres. Po przejściu na I/O APIC okazało się jednak,
    // że w QEMU tryb 3 zgłasza DWA przerwania na okres - zegar chodził dwa razy za szybko.
    // Tryb 2 daje krótki impuls raz na okres i działa poprawnie z oboma układami przerwań.
    port_byte_out(0x43, 0x34);

    // Rozbijamy nasz dzielnik (11931) na dwa jednobajtowe pakiety i wysyłamy na port 0x40.
    // Najpierw młodsze 8 bitów (LOW), potem starsze 8 bitów (HIGH).
    port_byte_out(0x40, divisor & 0xFF);
    port_byte_out(0x40, (divisor >> 8) & 0xFF);
}

// POTĘŻNA FUNKCJA SYSTEMOWA: SLEEP
// Wreszcie zasługuje na swoją nazwę: wątek, który ją woła, naprawdę zasypia,
// a procesor dostają inni (albo nikt - wtedy zasypia też procesor).
void sleep(int ticks) {
    if (task_current() == 0) {
        // Wątki jeszcze nie działają (wczesny start systemu): czekamy po staremu, w pętli
        unsigned int end_ticks = global_ticks + ticks;
        while (global_ticks < end_ticks) { }
        return;
    }
    task_sleep(ticks);
}

// STOPER W MILISEKUNDACH
// Zegar tyka co 10 ms - za rzadko, by mierzyć czas jednej klatki. Licznik cykli procesora
// jest dokładny, ale nie wiemy, ile cykli mieści się w milisekundzie. Mierzymy to raz:
// czekamy na tyknięcie zegara, odczytujemy licznik, czekamy 10 tyknięć i odczytujemy znowu.
static unsigned int cycles_per_ms = 1;

void stopwatch_calibrate() {
    unsigned int tick = global_ticks;
    while (global_ticks == tick) { }                    // Czekamy na równe tyknięcie
    unsigned long long start = read_cycle_counter();
    tick = global_ticks;
    while (global_ticks < tick + 10) { }                // 10 tyknięć = 100 ms
    cycles_per_ms = (unsigned int)((read_cycle_counter() - start) / 100);
    if (cycles_per_ms == 0) cycles_per_ms = 1;
}

unsigned int stopwatch_ms(unsigned long long since) {
    return (unsigned int)((read_cycle_counter() - since) / cycles_per_ms);
}
