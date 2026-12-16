// --- PLIK: include/hpet.h ---
// Zegar Mistrza: HPET (High Precision Event Timer) - licznik, który po prostu liczy w górę
#ifndef HPET_H_INCLUDED
#define HPET_H_INCLUDED

extern int hpet_present;                    // 1 = zegar HPET znaleziony i uruchomiony
extern unsigned int hpet_period_fs;         // Ile femtosekund trwa jedno tyknięcie licznika

void hpet_init();                           // Odwzorowuje rejestry (adres z tablic ACPI) i uruchamia licznik
unsigned long long hpet_counter();          // Surowa wartość 64-bitowego licznika
unsigned int hpet_counter_low();            // Dolne 32 bity licznika jednym odczytem (rozdział 13.10)
unsigned long long hpet_now_ns();           // Czas od uruchomienia licznika, w nanosekundach
void hpet_wait_us(unsigned int microseconds);   // Czeka w pętli podany czas (do kalibracji innych zegarów)

#endif
