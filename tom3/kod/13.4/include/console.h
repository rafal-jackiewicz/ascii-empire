// --- PLIK: include/console.h ---
// Tablica Ogłoszeń: dziennik jądra widoczny NA EKRANIE i zapamiętany w pamięci.
// Do tej pory dziennik szedł wyłącznie na port szeregowy. W maszynie wirtualnej to wygoda;
// prawdziwy komputer portu szeregowego zwykle nie ma - a czarny ekran nie mówi nic.
#ifndef CONSOLE_H_INCLUDED
#define CONSOLE_H_INCLUDED

#include "boot.h"
#include "types.h"

// Wczesny start: odwzorowuje bufor ramki w TYMCZASOWYCH tablicach stron (tych z kernel_entry.asm)
// i czyści ekran. Wołać zaraz po screen_init() - od tej chwili każda linia kprintf pojawia się na ekranie.
void console_early_init(const BootInfo* info, int slow);

// Po vmm_init(): bufor ramki ma nowy adres wirtualny w docelowych tablicach stron
void console_set_framebuffer(volatile unsigned char* framebuffer);

// Przyjmuje tekst od kprintf (wołane pod blokadą dziennika): zapamiętuje go i - póki tablica
// jest aktywna - rysuje na ekranie.
void console_write(const char* text);

// Gra przejmuje ekran: tablica przestaje rysować (dziennik nadal jest zapamiętywany).
// Z parametrem startowym "slow" najpierw daje 10 sekund na zdjęcie.
void console_stop();
int  console_active();              // 1 = linie dziennika trafiają teraz na ekran

// HISTORIA: ostatnie linie dziennika, do okna "Dziennik" (rozkaz "dziennik")
unsigned int console_bytes_written();                               // Ile bajtów dziennika zapisano od startu
int console_copy(unsigned int position, char* out, int size);       // Kopia fragmentu dziennika; -1 = już nadpisany
unsigned int console_line_count();                                  // Ile linii pamiętamy
int console_get_line(unsigned int age, char* out, int size);        // age 0 = najnowsza; zwraca długość albo -1

void logwin_init();                 // Okno "Dziennik" (plik logwin.c)
void logwin_show();
void logwin_page(int direction);  // -1 = strona starszych linii, 1 = strona nowszych

#endif
