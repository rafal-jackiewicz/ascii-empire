// --- PLIK: src/kprintf.c ---
// Własne "printf" jądra. Biblioteki standardowej nie mamy, więc piszemy je sami.

#include "kprintf.h"
#include "console.h"
#include "sync.h"
#include "serial.h"

// Pomocnik: dopisuje znak do bufora, pilnując jego rozmiaru
static void emit(char* buffer, int size, int* pos, char c) {
    if (*pos < size - 1) buffer[*pos] = c;
    (*pos)++;
}

// Zamiana liczby na tekst w podanym systemie liczbowym (10 lub 16).
// Cyfry powstają od końca, więc najpierw zbieramy je w tablicy pomocniczej.
static void emit_number(char* buffer, int size, int* pos, unsigned long long value,
                        int base, int upper, int negative, int width, char pad) {
    char digits[24];                            // Liczba 64-bitowa ma najwyżej 20 cyfr dziesiętnych
    int count = 0;
    const char* alphabet = upper ? "0123456789ABCDEF" : "0123456789abcdef";

    do {
        digits[count++] = alphabet[value % (unsigned int)base];
        value /= (unsigned int)base;
    } while (value != 0);

    int length = count + (negative ? 1 : 0);

    // Wypełnienie spacjami idzie przed znakiem minus, zerami - po nim
    if (pad == ' ') for (int i = length; i < width; i++) emit(buffer, size, pos, ' ');
    if (negative) emit(buffer, size, pos, '-');
    if (pad == '0') for (int i = length; i < width; i++) emit(buffer, size, pos, '0');

    while (count > 0) emit(buffer, size, pos, digits[--count]);
}

int kvsnprintf(char* buffer, int size, const char* format, va_list args) {
    int pos = 0;

    for (const char* p = format; *p != 0; p++) {
        if (*p != '%') {
            emit(buffer, size, &pos, *p);
            continue;
        }

        p++; // Znak po procencie
        char pad = ' ';
        int width = 0;
        int left = 0;                               // Minus: wyrównanie do lewej (tylko dla %s)
        if (*p == '-') { left = 1; p++; }
        if (*p == '0') { pad = '0'; p++; }
        while (*p >= '0' && *p <= '9') { width = width * 10 + (*p - '0'); p++; }
        // Litera "l" przed rodzajem (%lu, %lx) zapowiada liczbę typu long - u nas: wielkości adresu.
        // Dwie litery (%llu, %llx): liczbę 64-bitową, niezależnie od procesora.
        int longer = 0;
        while (*p == 'l') { longer++; p++; }

        switch (*p) {
            case 'd': {
                int v = va_arg(args, int);
                unsigned int magnitude = (v < 0) ? (unsigned int)(-(v + 1)) + 1 : (unsigned int)v;
                emit_number(buffer, size, &pos, magnitude, 10, 0, v < 0, width, pad);
                break;
            }
            case 'u':
            case 'x':
            case 'X': {
                unsigned long long v = longer >= 2 ? va_arg(args, unsigned long long) : longer == 1 ? va_arg(args, unsigned long) : va_arg(args, unsigned int);
                emit_number(buffer, size, &pos, v, *p == 'u' ? 10 : 16, *p == 'X', 0, width, pad);
                break;
            }
            case 'p':
                emit(buffer, size, &pos, '0'); emit(buffer, size, &pos, 'x');
                emit_number(buffer, size, &pos, (uptr)va_arg(args, void*), 16, 0, 0, (int)sizeof(void*) * 2, '0');     // 8 albo 16 cyfr
                break;
            case 's': {
                const char* s = va_arg(args, const char*);
                if (s == 0) s = "(null)";
                // Szerokość liczymy w ZNAKACH, nie w bajtach: polskie litery w UTF-8 zajmują
                // dwa bajty, z których drugi ma zawsze postać 10xxxxxx - jego nie liczymy.
                int length = 0;
                for (const char* c = s; *c != 0; c++) {
                    if (((unsigned char)*c & 0xC0) != 0x80) length++;
                }
                if (!left) for (int i = length; i < width; i++) emit(buffer, size, &pos, ' ');
                while (*s != 0) emit(buffer, size, &pos, *s++);
                if (left) for (int i = length; i < width; i++) emit(buffer, size, &pos, ' ');
                break;
            }
            case 'c': emit(buffer, size, &pos, (char)va_arg(args, int)); break;
            case '%': emit(buffer, size, &pos, '%'); break;
            case 0:   p--; break;                       // Samotny procent na końcu napisu
            default:  emit(buffer, size, &pos, '%'); emit(buffer, size, &pos, *p); break;
        }
    }

    // Zero kończące napis - zawsze, nawet gdy tekst został obcięty
    if (size > 0) buffer[(pos < size) ? pos : size - 1] = 0;
    return pos;
}

int ksnprintf(char* buffer, int size, const char* format, ...) {
    va_list args;
    va_start(args, format);
    int length = kvsnprintf(buffer, size, format, args);
    va_end(args);
    return length;
}

static Spinlock serial_lock = SPINLOCK_INIT;
int kprintf_emergency = 0;          // Ustawia panic(): od tej chwili piszemy bez blokady

void kprintf(const char* format, ...) {
    char line[256];
    va_list args;
    va_start(args, format);
    kvsnprintf(line, sizeof(line), format, args);
    va_end(args);

    // Całą linię wysyłamy pod blokadą, żeby dwa wątki piszące naraz nie przeplotły
    // swoich komunikatów litera po literze. Wyjątek: podczas paniki piszemy bez blokady -
    // system stoi, a blokadę mógł trzymać akurat ten, kto zawinił.
    if (!kprintf_emergency) spin_lock(&serial_lock);
    for (char* p = line; *p != 0; p++) serial_putc(*p);
    console_write(line);            // Tablica Ogłoszeń: historia w pamięci i - podczas startu - ekran
    if (!kprintf_emergency) spin_unlock(&serial_lock);
}
