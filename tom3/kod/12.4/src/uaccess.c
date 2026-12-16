// --- PLIK: src/uaccess.c ---
// Nieufny Urzędnik: jądro nie wierzy żadnemu adresowi, który dostało od programu.
//
// Program użytkownika nie może sam dotknąć pamięci jądra - pilnuje tego procesor.
// Ale JĄDRO może wszystko. Jeśli więc program poda adres, a jądro pod niego napisze,
// to procesor nie zaprotestuje: z jego punktu widzenia pisze pierścień 0.
// Jedyną zaporą jest sprawdzenie adresu, ZANIM go użyjemy.

#include "pmm.h"
#include "vmm.h"
#include "uaccess.h"

int user_range_ok(uptr address, unsigned int size, int write) {
    if (size == 0) return 1;
    uptr last = address + size - 1;
    if (last < address) return 0;               // Obszar "zawija się" przez koniec przestrzeni adresowej
    if (last >= USER_LIMIT) return 0;           // Wychodzi poza dolną połowę - to nie jest pamięć programów

    // Sam zakres to za mało: pod adresem musi być strona, i to strona użytkownika.
    // Sprawdzamy każdą stronę, której obszar dotyka.
    for (uptr page = PAGE_BASE(address); ; page += PAGE_SIZE) {
        if (!vmm_user_page_ok(page, write)) return 0;
        if (page >= PAGE_BASE(last)) break;
    }
    return 1;
}

int copy_from_user(void* kernel_destination, const void* user_source, unsigned int size) {
    if (!user_range_ok((uptr)user_source, size, 0)) return 0;
    const unsigned char* source = (const unsigned char*)user_source;
    unsigned char* destination = (unsigned char*)kernel_destination;
    for (unsigned int i = 0; i < size; i++) destination[i] = source[i];
    return 1;
}

int copy_to_user(void* user_destination, const void* kernel_source, unsigned int size) {
    if (!user_range_ok((uptr)user_destination, size, 1)) return 0;
    const unsigned char* source = (const unsigned char*)kernel_source;
    unsigned char* destination = (unsigned char*)user_destination;
    for (unsigned int i = 0; i < size; i++) destination[i] = source[i];
    return 1;
}

int copy_string_from_user(char* kernel_destination, const char* user_source, unsigned int max) {
    // Długości napisu nie znamy z góry, więc sprawdzamy bajt po bajcie. Sprawdzenie strony
    // powtarzamy tylko wtedy, gdy wchodzimy na nową stronę (albo przy pierwszym bajcie).
    for (unsigned int i = 0; i < max; i++) {
        uptr address = (uptr)user_source + i;
        if (i == 0 || (address & 0xFFF) == 0) {
            if (!user_range_ok(address, 1, 0)) return 0;
        }
        kernel_destination[i] = user_source[i];
        if (user_source[i] == 0) return 1;
    }
    kernel_destination[max - 1] = 0;            // Za długi napis obcinamy
    return 1;
}
