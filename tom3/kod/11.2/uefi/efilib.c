// --- PLIK: uefi/efilib.c ---
// Pisanie na ekran firmware i na port szeregowy.

#include <stdarg.h>
#include "efilib.h"

static EFI_SYSTEM_TABLE* system_table = 0;
static int console_on = 0;

void efilib_init(EFI_SYSTEM_TABLE* st) {
    system_table = st;
    console_on = 1;
}

void efilib_console_off(void) { console_on = 0; }

// Port szeregowy COM1 (0x3F8). Program UEFI działa w pierścieniu 0, więc rozkazy in/out są dozwolone.
static void serial_byte(unsigned char value) {
    unsigned char status;
    do {
        __asm__ volatile("inb %%dx, %%al" : "=a" (status) : "d" ((unsigned short)0x3FD));
    } while (!(status & 0x20));             // Czekamy, aż nadajnik będzie wolny
    __asm__ volatile("outb %%al, %%dx" : : "a" (value), "d" ((unsigned short)0x3F8));
}

// Bufor na znaki dla ekranu. OutputString chce napisu zakończonego zerem, więc zbieramy
// znaki i oddajemy je porcjami.
static CHAR16 screen_buffer[128];
static int screen_used = 0;

static void screen_flush(void) {
    if (screen_used == 0) return;
    screen_buffer[screen_used] = 0;
    if (console_on) system_table->ConOut->OutputString(system_table->ConOut, screen_buffer);
    screen_used = 0;
}

static void screen_char(CHAR16 c) {
    if (c == '\n') screen_char('\r');       // Konsola UEFI wymaga pary CR LF
    screen_buffer[screen_used++] = c;
    if (screen_used >= 126) screen_flush();
}

// POLSKIE LITERY NA EKRANIE FIRMWARE
// Specyfikacja nie obiecuje, że czcionka firmware zna cokolwiek poza podstawowym alfabetem łacińskim.
// Sprawdziliśmy: OVMF zamiast "ź" i "ł" nie rysuje nic. Dlatego na ekran firmware wysyłamy litery
// bez ogonków. Polskie znaki wrócą, gdy ekran przejmie nasze jądro z własną czcionką.
static CHAR16 without_tail(unsigned int code) {
    static const struct { unsigned short code; char plain; } table[] = {
        { 0x0105, 'a' }, { 0x0104, 'A' }, { 0x0107, 'c' }, { 0x0106, 'C' }, { 0x0119, 'e' }, { 0x0118, 'E' },
        { 0x0142, 'l' }, { 0x0141, 'L' }, { 0x0144, 'n' }, { 0x0143, 'N' }, { 0x00F3, 'o' }, { 0x00D3, 'O' },
        { 0x015B, 's' }, { 0x015A, 'S' }, { 0x017A, 'z' }, { 0x0179, 'Z' }, { 0x017C, 'z' }, { 0x017B, 'Z' },
    };
    for (unsigned int i = 0; i < sizeof(table) / sizeof(table[0]); i++) {
        if (table[i].code == code) return (CHAR16)table[i].plain;
    }
    return (CHAR16)code;
}

// Jeden bajt tekstu UTF-8. Dopóki działa konsola firmware, piszemy przez nią (OVMF samo powiela
// jej tekst na port szeregowy). Po ExitBootServices konsoli już nie ma - zostaje port szeregowy,
// na który wysyłamy bajty bez zmian, tak jak robi to jądro.
static unsigned int pending = 0;            // Pierwszy bajt znaku dwubajtowego, czekający na drugi
static void put_byte(unsigned char c) {
    if (!console_on) { serial_byte(c); return; }
    if (pending != 0) {
        screen_char(without_tail(((pending & 0x1F) << 6) | (c & 0x3F)));
        pending = 0;
    } else if ((c & 0xE0) == 0xC0) {
        pending = c;
    } else {
        screen_char(c);
    }
}

static void put_text(const char* text) {
    while (*text != 0) put_byte((unsigned char)*text++);
}

static void put_number(UINT64 value, unsigned int base, int width, char pad, int left) {
    char digits[24];
    int n = 0;
    do {
        unsigned int d = (unsigned int)(value % base);
        digits[n++] = (char)(d < 10 ? '0' + d : 'a' + d - 10);
        value /= base;
    } while (value != 0);
    if (!left) for (int i = n; i < width; i++) put_byte((unsigned char)pad);
    for (int i = n - 1; i >= 0; i--) put_byte((unsigned char)digits[i]);
    if (left) for (int i = n; i < width; i++) put_byte(' ');
}

void print(const char* format, ...) {
    va_list args;
    va_start(args, format);
    for (const char* p = format; *p != 0; p++) {
        if (*p != '%') { put_byte((unsigned char)*p); continue; }
        p++;
        int left = 0, width = 0;
        char pad = ' ';
        if (*p == '-') { left = 1; p++; }
        if (*p == '0') { pad = '0'; p++; }
        while (*p >= '0' && *p <= '9') width = width * 10 + (*p++ - '0');
        switch (*p) {
            case 'u': put_number(va_arg(args, unsigned int), 10, width, pad, left); break;
            case 'd': {
                int v = va_arg(args, int);
                if (v < 0) { put_byte('-'); v = -v; }
                put_number((UINT64)v, 10, width, pad, left);
                break;
            }
            case 'x': put_number(va_arg(args, unsigned int), 16, width, pad, left); break;
            case 'p': put_text("0x"); put_number((UINT64)va_arg(args, void*), 16, 16, '0', 0); break;
            case 's': {
                const char* s = va_arg(args, const char*);
                int length = 0;
                for (const char* c = s; *c != 0; c++) if (((unsigned char)*c & 0xC0) != 0x80) length++;
                if (!left) for (int i = length; i < width; i++) put_byte(' ');
                put_text(s);
                if (left) for (int i = length; i < width; i++) put_byte(' ');
                break;
            }
            case 'c': put_byte((unsigned char)va_arg(args, int)); break;
            case '%': put_byte('%'); break;
            default:  put_byte('%'); put_byte((unsigned char)*p); break;
        }
    }
    va_end(args);
    screen_flush();
}

void print16(const CHAR16* text) {
    for (; *text != 0; text++) {
        if (console_on) screen_char(*text);
        else serial_byte(*text < 128 ? (unsigned char)*text : '?');
    }
    screen_flush();
}

// Kompilator potrafi sam z siebie wstawić wywołanie memset albo memcpy (na przykład przy
// zerowaniu tablicy na stosie). Biblioteki standardowej tu nie ma, więc dostarczamy własne.
void* memset(void* destination, int value, UINTN size) {
    UINT8* d = (UINT8*)destination;
    for (UINTN i = 0; i < size; i++) d[i] = (UINT8)value;
    return destination;
}

void* memcpy(void* destination, const void* source, UINTN size) {
    UINT8* d = (UINT8*)destination;
    const UINT8* s = (const UINT8*)source;
    for (UINTN i = 0; i < size; i++) d[i] = s[i];
    return destination;
}
