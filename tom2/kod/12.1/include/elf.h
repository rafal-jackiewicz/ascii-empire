// --- PLIK: include/elf.h ---
// Zwój z Rozkazami: format plików wykonywalnych ELF (wersja 32-bitowa)
#ifndef ELF_H_INCLUDED
#define ELF_H_INCLUDED

// Nagłówek pliku: pierwsze 52 bajty każdego pliku ELF
typedef struct {
    unsigned char ident[16];        // 0x7F 'E' 'L' 'F', potem klasa, kolejność bajtów, wersja...
    unsigned short type;            // 2 = plik wykonywalny
    unsigned short machine;         // 3 = procesor Intel 80386
    unsigned int version;
    unsigned int entry;             // Adres pierwszej instrukcji programu
    unsigned int phoff;             // Gdzie w pliku zaczyna się tablica nagłówków programu
    unsigned int shoff;             // Gdzie zaczyna się tablica sekcji (nam niepotrzebna)
    unsigned int flags;
    unsigned short ehsize;
    unsigned short phentsize;       // Rozmiar jednego nagłówka programu
    unsigned short phnum;           // Liczba nagłówków programu
    unsigned short shentsize;
    unsigned short shnum;
    unsigned short shstrndx;
} __attribute__((packed)) ElfHeader;

// Nagłówek programu: opis jednego SEGMENTU, czyli kawałka pliku, który ma trafić do pamięci
typedef struct {
    unsigned int type;              // 1 = PT_LOAD: "wczytaj mnie"
    unsigned int offset;            // Gdzie w pliku leżą bajty segmentu
    unsigned int vaddr;             // Pod jaki adres wirtualny mają trafić
    unsigned int paddr;
    unsigned int filesz;            // Ile bajtów jest w pliku...
    unsigned int memsz;             // ...a ile segment zajmuje w pamięci (różnica to zmienne zerowane, .bss)
    unsigned int flags;             // Prawa: 1 = wykonywanie, 2 = zapis, 4 = odczyt
    unsigned int align;
} __attribute__((packed)) ElfProgramHeader;

#define ELF_PT_LOAD   1
#define ELF_PF_WRITE  2

// Wczytuje plik ELF do wskazanej przestrzeni adresowej. Zwraca 1 i adres wejścia albo 0
// i krótki opis tego, co się w pliku nie spodobało.
int elf_load(const unsigned char* file, unsigned int size, unsigned int space,
             unsigned int* entry, const char** error);

#endif
