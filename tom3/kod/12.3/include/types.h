// --- PLIK: include/types.h ---
// Typy o znanej szerokości. Przez dwa i pół tomu "unsigned int" znaczyło u nas wszystko naraz:
// licznik, kolor piksela, rejestr urządzenia - i ADRES. W trybie 32-bitowym to się zgadzało,
// bo adres miał 32 bity. W trybie 64-bitowym adres ma 64 bity, a unsigned int - nadal 32.
// Zanim przeprowadzimy jądro, każdy adres musi dostać typ, który rośnie razem z procesorem.
#ifndef TYPES_H_INCLUDED
#define TYPES_H_INCLUDED

// "Liczba wielkości adresu". Typ unsigned long ma w naszych kompilatorach 32 bity przy budowaniu
// dla i386 i 64 bity przy budowaniu dla x86-64 - zawsze tyle, ile wskaźnik. Używamy go dla adresów
// wirtualnych i fizycznych oraz wszędzie, gdzie wskaźnik zamienia się na liczbę i z powrotem.
typedef unsigned long uptr;

// Liczby o szerokości niezależnej od procesora - dla rejestrów urządzeń, formatów plików i protokołów
typedef unsigned char      u8;
typedef unsigned short     u16;
typedef unsigned int       u32;
typedef unsigned long long u64;

// Sprawdzian w czasie kompilacji: jeśli któreś założenie jest fałszywe, budowanie się nie uda.
// (Dawniej robiło się to tablicą o ujemnym rozmiarze; od standardu C11 jest słowo _Static_assert.)
_Static_assert(sizeof(uptr) == sizeof(void*), "uptr musi mieć rozmiar wskaźnika");
_Static_assert(sizeof(u32) == 4 && sizeof(u64) == 8, "u32 i u64 muszą mieć 4 i 8 bajtów");

// KONTROLA NAPISÓW FORMATUJĄCYCH. Atrybut "format" mówi kompilatorowi, że funkcja rozumie napisy
// takie jak printf - i że ma przy każdym wywołaniu sprawdzić, czy argumenty pasują do znaczników.
// W 32 bitach pomyłka "%x dla wskaźnika" uchodziła płazem, bo int i wskaźnik miały po 4 bajty.
// W 64 bitach to już błąd: połowa adresu znika, a "%p dla liczby int" drukuje śmieci.
#define PRINTF_LIKE(format_index, first_argument) __attribute__((format(printf, format_index, first_argument)))

#endif
