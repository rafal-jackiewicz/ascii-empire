// --- PLIK: src/hpet.c ---
// Zegar Mistrza: HPET.
// Układ PIT z 1981 roku liczy z częstotliwością 1,19 MHz i ma 16-bitowy licznik, którego nie da się
// wygodnie odczytać. HPET to licznik 64-bitowy o częstotliwości co najmniej 10 MHz, widoczny
// w pamięci. Nie trzeba go o nic prosić - wystarczy go włączyć i czytać.

#include "kprintf.h"
#include "vmm.h"
#include "acpi.h"
#include "hpet.h"

int hpet_present = 0;
unsigned int hpet_period_fs = 0;

static volatile unsigned int* hpet = 0;     // Rejestry są 64-bitowe; czytamy je połówkami po 32 bity

#define HPET_CAPABILITIES   0x000           // Górne 32 bity: długość tyknięcia w femtosekundach
#define HPET_CONFIG         0x010           // Bit 0: licznik pracuje
#define HPET_COUNTER        0x0F0           // Licznik główny

void hpet_init() {
    if (!acpi.present || acpi.hpet_address == 0) {
        kprintf("HPET: tablice ACPI nie wymieniają takiego zegara\n");
        return;
    }
    hpet = (volatile unsigned int*)vmm_map_device(acpi.hpet_address, 0x400);
    if (hpet == 0) return;

    hpet_period_fs = hpet[HPET_CAPABILITIES / 4 + 1];
    // Standard pozwala najwyżej na 100 nanosekund (100 milionów femtosekund) na tyknięcie.
    // Wartość spoza zakresu oznacza, że czytamy nie to, co trzeba.
    if (hpet_period_fs == 0 || hpet_period_fs > 100000000) {
        kprintf("HPET: podejrzana długość tyknięcia (%u fs) - nie używam\n", hpet_period_fs);
        return;
    }

    hpet[HPET_CONFIG / 4] &= ~1u;           // Stop
    hpet[HPET_COUNTER / 4] = 0;             // Zerujemy obie połówki licznika
    hpet[HPET_COUNTER / 4 + 1] = 0;
    hpet[HPET_CONFIG / 4] |= 1;             // Start
    hpet_present = 1;

    unsigned int khz = (unsigned int)(1000000000000ULL / hpet_period_fs);
    kprintf("HPET: licznik pod adresem fizycznym 0x%08x, tyknięcie co %u fs (%u.%03u MHz)\n",
            acpi.hpet_address, hpet_period_fs, khz / 1000, khz % 1000);
}

// Licznik ma 64 bity, a my czytamy po 32. Między odczytem połówek dolna mogła się "przekręcić"
// i podbić górną - wynik byłby wtedy o ponad 4 miliardy tyknięć błędny. Czytamy więc górną
// połowę dwa razy: jeśli się nie zmieniła, odczyt dolnej jest z nią zgodny.
unsigned long long hpet_counter() {
    unsigned int high, low, high_again;
    do {
        high = hpet[HPET_COUNTER / 4 + 1];
        low = hpet[HPET_COUNTER / 4];
        high_again = hpet[HPET_COUNTER / 4 + 1];
    } while (high != high_again);
    return ((unsigned long long)high << 32) | low;
}

// Rozdział 13.10: sama dolna połowa licznika - JEDEN odczyt. Do mierzenia krótkich odstępów wystarcza
// (różnica dwóch odczytów jest poprawna, dopóki odstęp jest krótszy niż pełny obrót 32 bitów).
unsigned int hpet_counter_low() { return hpet[HPET_COUNTER / 4]; }

unsigned long long hpet_now_ns() {
    if (!hpet_present) return 0;
    unsigned long long ticks = hpet_counter();
    // ticks * okres / 1 000 000 - liczone w dwóch kawałkach, żeby iloczyn nie przekroczył 64 bitów
    return (ticks / 1000000) * hpet_period_fs + (ticks % 1000000) * hpet_period_fs / 1000000;
}

void hpet_wait_us(unsigned int microseconds) {
    unsigned long long end = hpet_now_ns() + (unsigned long long)microseconds * 1000;
    while (hpet_now_ns() < end) { }
}
