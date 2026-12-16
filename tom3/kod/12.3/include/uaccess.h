// --- PLIK: include/uaccess.h ---
// Nieufny Urzędnik: bezpieczne sięganie do pamięci programu użytkownika
#ifndef UACCESS_H_INCLUDED
#define UACCESS_H_INCLUDED
#include "types.h"

// Czy cały obszar [address, address + size) leży w pamięci użytkownika i wolno go czytać
// (a przy write = 1 także zapisywać) z pierścienia 3?
int user_range_ok(uptr address, unsigned int size, int write);

// Kopiowanie między jądrem a programem. Zwracają 1, gdy się udało, 0 gdy adres jest zły.
int copy_from_user(void* kernel_destination, const void* user_source, unsigned int size);
int copy_to_user(void* user_destination, const void* kernel_source, unsigned int size);

// Kopiuje napis zakończony zerem, najwyżej 'max' bajtów (razem z zerem); dłuższy obcina.
// Zwraca 1, gdy się udało, 0 gdy napis wychodzi poza pamięć programu.
int copy_string_from_user(char* kernel_destination, const char* user_source, unsigned int max);

#endif
