// --- PLIK: src/timer.c ---
// Zegar systemowy (PIT albo licznik Local APIC), funkcja sleep i stoper

#include "io.h"
#include "kprintf.h"
#include "timer.h"
#include "irqchip.h"
#include "hpet.h"
#include "task.h"
#include "cpu.h"

// NASZA TABLICA Z KRESKAMI
// Słowo "volatile" jest tu krytyczne! Mówimy kompilatorowi: "Zważaj, ta zmienna
// może zostać zmieniona w każdej chwili przez niewidzialne przerwanie sprzętowe w tle!"
volatile unsigned int global_ticks = 0;

// Sprawdzian dokładności: co 100 tyknięć notujemy wskazanie zegara HPET. Robimy to TUTAJ, w procedurze
// przerwania, a nie w zwykłym wątku - wątek mógłby zostać wywłaszczony w połowie pomiaru i zmierzyłby
// własne czekanie w kolejce do procesora zamiast zegara.
static unsigned long long second_started_ns = 0;
static volatile unsigned int last_second_us = 0;        // Ile mikrosekund trwało ostatnie 100 tyknięć

// Rozdział 13.10: jedna sekunda to za krótko, żeby ocenić zegar - moment wejścia do procedury przerwania
// "pływa" o kilka mikrosekund, a to już kilka części na milion. Notujemy więc także POCZĄTEK całego
// pomiaru: im dłużej system pracuje, tym mniej znaczy pływanie obu końców.
static unsigned long long measure_started_ns = 0;
static unsigned int measure_started_tick = 0;
static volatile unsigned long long measure_last_ns = 0;
static volatile unsigned int measure_last_tick = 0;

static void check_second() {
    if (!hpet_present || global_ticks % 100 != 0) return;
    unsigned long long now = hpet_now_ns();
    if (second_started_ns != 0) last_second_us = (unsigned int)((now - second_started_ns) / 1000);
    second_started_ns = now;
    if (measure_started_ns == 0) { measure_started_ns = now; measure_started_tick = global_ticks; }
    measure_last_ns = now; measure_last_tick = global_ticks;
}

// REAKCJA NA DZWONEK ZEGARA
void timer_handler_c() {
    global_ticks++; // Tyk! Stawiamy kreskę.
    check_second();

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

// To samo tyknięcie, ale z licznika wbudowanego w Local APIC (od rozdziału 1.3).
// Różni się tylko sposobem potwierdzenia: to przerwanie nie przechodzi przez I/O APIC.
volatile unsigned int lapic_timer_ticks = 0;

void apic_timer_handler_c() {
    // To przerwanie dostaje KAŻDY procesor, ze swojego własnego licznika. Wspólny zegar systemowy
    // prowadzi tylko procesor 0 - inaczej czas płynąłby tyle razy szybciej, ile mamy procesorów.
    if (cpu_index() == 0) {
        global_ticks++;
        check_second();
        lapic_timer_ticks++;
    }
    lapic_done();
    task_tick();        // Planowanie: każdy procesor dla siebie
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
    // Z zegarem HPET kalibracja jest dokładniejsza i nie zależy od tyknięć: mierzymy, ile cykli
    // procesora mija przez 20 ms odmierzone licznikiem o rozdzielczości nanosekund.
    if (hpet_present) {
        unsigned long long start_cycles = read_cycle_counter();
        hpet_wait_us(20000);
        cycles_per_ms = (unsigned int)((read_cycle_counter() - start_cycles) / 20);
        if (cycles_per_ms == 0) cycles_per_ms = 1;
        return;
    }
    // Bez HPET: mierzymy tyknięciami zegara systemowego - z wyjściem awaryjnym, gdyby nie tykał
    // (patrz wait_for_ticks w irqchip.c; tu ta sama myśl w krótszej postaci).
    unsigned int tick = global_ticks;
    unsigned long spins = 0;
    while (global_ticks == tick && ++spins < 400000000ul) { }
    unsigned long long start = read_cycle_counter();
    tick = global_ticks;
    while (global_ticks < tick + 10 && ++spins < 800000000ul) { }
    if (global_ticks < tick + 10) {
        kprintf("Zegar: BŁĄD - zegar systemowy nie tyka; stoper klatek będzie pokazywał bzdury, a gra nie ruszy z miejsca\n");
        return;
    }
    cycles_per_ms = (unsigned int)((read_cycle_counter() - start) / 100);
    if (cycles_per_ms == 0) cycles_per_ms = 1;
}

// RAPORT O ZEGARACH (klawisz F10): skąd biorą się tyknięcia i jak dokładne są
void clocks_report() {
    kprintf("[%u] Zegary: tyknięcia systemowe daje %s\n", global_ticks, lapic_timer_counts_per_tick ? "licznik Local APIC" : "układ PIT");
    if (lapic_timer_counts_per_tick) {
        // Licznik (od rozdziału 13.10 bez dzielnika) robi 'counts' kroków na 10 ms
        unsigned int bus_khz = lapic_timer_counts_per_tick / 100;       // Uwaga na nazwę: wynik jest w dziesiątkach kHz
        kprintf("      licznik Local APIC: %u jednostek na tyknięcie (magistrala ok. %u.%u MHz), tyknięć z niego: %u\n",
                lapic_timer_counts_per_tick, bus_khz / 100, bus_khz % 100 / 10, lapic_timer_ticks);
    }
    kprintf("      stoper: %u cykli procesora na milisekundę\n", cycles_per_ms);
    if (!hpet_present) { kprintf("      zegar HPET: brak - nie ma czym sprawdzić dokładności\n"); return; }

    // Sprawdzian: 100 tyknięć powinno trwać dokładnie sekundę (pomiar z procedury przerwania, patrz wyżej)
    if (last_second_us == 0) { kprintf("      sprawdzian: jeszcze nie minęła pełna sekunda pomiaru\n"); return; }
    int error = (int)last_second_us - 1000000;
    kprintf("      sprawdzian: ostatnie 100 tyknięć trwało %u mikrosekund według HPET (błąd %d na milion)\n", last_second_us, error);
    unsigned int ticks = measure_last_tick - measure_started_tick;
    if (ticks >= 1000) {                                    // Długi pomiar ma sens po co najmniej 10 sekundach
        long long expected_us = (long long)ticks * 10000;
        long long real_us = (long long)((measure_last_ns - measure_started_ns) / 1000);
        long long ppm10 = (real_us - expected_us) * 10000000 / expected_us;      // W dziesiątych częściach na milion
        kprintf("      długi pomiar: %u tyknięć trwało %u.%06u s według HPET (błąd %s%u.%u na milion)\n", ticks,
                (unsigned int)(real_us / 1000000), (unsigned int)(real_us % 1000000), ppm10 < 0 ? "-" : "",
                (unsigned int)((ppm10 < 0 ? -ppm10 : ppm10) / 10), (unsigned int)((ppm10 < 0 ? -ppm10 : ppm10) % 10));
    }
}

unsigned int stopwatch_ms(unsigned long long since) {
    return (unsigned int)((read_cycle_counter() - since) / cycles_per_ms);
}
