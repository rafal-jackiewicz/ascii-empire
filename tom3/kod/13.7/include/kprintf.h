// --- PLIK: include/kprintf.h ---
#ifndef KPRINTF_H_INCLUDED
#define KPRINTF_H_INCLUDED
#include "types.h"

#include <stdarg.h>   // Jeden z niewielu "standardowych" nagłówków, na jakie możemy sobie pozwolić:
                      // dostarcza go sam kompilator, nie system operacyjny.

// Formatuje napis do bufora (zawsze kończy go zerem). Zwraca długość napisu.
// Obsługiwane: %d %u %x %X %p %s %c %%  oraz szerokość pola, np. %5d, %08x albo %-12s
int kvsnprintf(char* buffer, int size, const char* format, va_list args);
int ksnprintf(char* buffer, int size, const char* format, ...) PRINTF_LIKE(3, 4);

// Formatuje napis i wysyła go na port szeregowy (dziennik jądra)
void kprintf(const char* format, ...) PRINTF_LIKE(1, 2);

extern int kprintf_emergency;      // 1 = trwa panika, kprintf pomija blokadę

#endif
