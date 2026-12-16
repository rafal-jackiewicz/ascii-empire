// --- PLIK: user/lib/printf.c ---
// Elementarz: formatowanie tekstu.
// Jądro ma własne kvsnprintf, ale program użytkownika nie może go zawołać - kod jądra leży
// w pamięci, do której pierścień 3 nie ma wstępu. Biblioteka musi mieć swoją wersję.
// Tak właśnie jest w każdym systemie: printf z biblioteki C działa w całości w programie,
// a jądro dostaje już gotowy napis.

#include <stdarg.h>
#include "ae.h"

static void put(char* buffer, int size, int* position, char c) {
    if (*position < size - 1) buffer[*position] = c;
    (*position)++;
}

static void put_number(char* buffer, int size, int* position, unsigned int value, unsigned int base) {
    char digits[12];
    int count = 0;
    do {
        unsigned int digit = value % base;
        digits[count++] = (char)(digit < 10 ? '0' + digit : 'a' + digit - 10);
        value /= base;
    } while (value != 0);
    while (count > 0) put(buffer, size, position, digits[--count]);
}

static int format(char* buffer, int size, const char* text, va_list args) {
    int position = 0;
    for (const char* p = text; *p != 0; p++) {
        if (*p != '%') {
            put(buffer, size, &position, *p);
            continue;
        }
        p++;
        switch (*p) {
            case 'd': {
                int value = va_arg(args, int);
                if (value < 0) {
                    put(buffer, size, &position, '-');
                    put_number(buffer, size, &position, (unsigned int)(-(value + 1)) + 1, 10);
                } else {
                    put_number(buffer, size, &position, (unsigned int)value, 10);
                }
                break;
            }
            case 'u': put_number(buffer, size, &position, va_arg(args, unsigned int), 10); break;
            case 'x': put_number(buffer, size, &position, va_arg(args, unsigned int), 16); break;
            case 'c': put(buffer, size, &position, (char)va_arg(args, int)); break;
            case 's': {
                const char* s = va_arg(args, const char*);
                while (*s != 0) put(buffer, size, &position, *s++);
                break;
            }
            case '%': put(buffer, size, &position, '%'); break;
            case 0:   p--; break;
            default:  put(buffer, size, &position, '%'); put(buffer, size, &position, *p); break;
        }
    }
    if (size > 0) buffer[position < size ? position : size - 1] = 0;
    return position;
}

int ae_snprintf(char* buffer, int size, const char* text, ...) {
    va_list args;
    va_start(args, text);
    int length = format(buffer, size, text, args);
    va_end(args);
    return length;
}

void ae_printf(const char* text, ...) {
    char line[128];                 // Bufor na stosie PROGRAMU
    va_list args;
    va_start(args, text);
    format(line, sizeof(line), text, args);
    va_end(args);
    ae_log(line);                   // Jedno wywołanie systemowe na całą linię
}

void ae_fprintf(int fd, const char* text, ...) {
    char line[128];
    va_list args;
    va_start(args, text);
    int length = format(line, sizeof(line), text, args);
    va_end(args);
    if (length > (int)sizeof(line) - 1) length = sizeof(line) - 1;     // Za długą linię obcinamy
    ae_write(fd, line, length);
}
