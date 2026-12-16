// --- PLIK: include/elf.h ---
// Zwój z Rozkazami: format plików wykonywalnych ELF (wersja 64-bitowa)
#ifndef ELF_H_INCLUDED
#define ELF_H_INCLUDED

#include "types.h"

// Nagłówek pliku: pierwsze 64 bajty każdego pliku ELF64. Pola są te same co w ELF32 -
// adresy i przesunięcia urosły po prostu z 4 do 8 bajtów.
typedef struct {
    unsigned char ident[16];        // 0x7F 'E' 'L' 'F', potem klasa (2 = 64 bity), kolejność bajtów, wersja...
    unsigned short type;            // 2 = plik wykonywalny
    unsigned short machine;         // 62 = procesor x86-64
    unsigned int version;
    u64 entry;                      // Adres pierwszej instrukcji programu
    u64 phoff;                      // Gdzie w pliku zaczyna się tablica nagłówków programu
    u64 shoff;                      // Gdzie zaczyna się tablica sekcji (nam niepotrzebna)
    unsigned int flags;
    unsigned short ehsize;
    unsigned short phentsize;       // Rozmiar jednego nagłówka programu
    unsigned short phnum;           // Liczba nagłówków programu
    unsigned short shentsize;
    unsigned short shnum;
    unsigned short shstrndx;
} __attribute__((packed)) ElfHeader;

// Nagłówek programu: opis jednego SEGMENTU. Tu zmieniła się także KOLEJNOŚĆ pól:
// flagi przeniosły się z końca na drugie miejsce (żeby 8-bajtowe pola leżały równo).
typedef struct {
    unsigned int type;              // 1 = PT_LOAD: "wczytaj mnie"
    unsigned int flags;             // Prawa: 1 = wykonywanie, 2 = zapis, 4 = odczyt
    u64 offset;                     // Gdzie w pliku leżą bajty segmentu
    u64 vaddr;                      // Pod jaki adres wirtualny mają trafić
    u64 paddr;
    u64 filesz;                     // Ile bajtów jest w pliku...
    u64 memsz;                      // ...a ile segment zajmuje w pamięci (różnica to zmienne zerowane, .bss)
    u64 align;
} __attribute__((packed)) ElfProgramHeader;

_Static_assert(sizeof(ElfHeader) == 64, "nagłówek ELF64 ma 64 bajty");
_Static_assert(sizeof(ElfProgramHeader) == 56, "nagłówek programu ELF64 ma 56 bajtów");

#define ELF_PT_LOAD   1
#define ELF_PF_EXECUTE 1
#define ELF_PF_WRITE  2

// Wczytuje plik ELF do wskazanej przestrzeni adresowej. Zwraca 1 i adres wejścia albo 0
// i krótki opis tego, co się w pliku nie spodobało.
int elf_load(const unsigned char* file, unsigned int size, uptr space,
             uptr* entry, const char** error);

#endif
