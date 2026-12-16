// --- PLIK: narzedzia/mkmbr.c ---
// Program dla Linuksa (nie dla naszego jądra): tworzy obraz dysku z KLASYCZNĄ tablicą partycji MBR
// i dwiema partycjami: FAT32 od 1 MB oraz - od rozdziału 13.2 - partycją dziennika na ostatnich 2 MB.
// Powstał w rozdziale 12.6, gdy komputer testowy
// nie chciał wystartować z pamięci USB z tablicą GPT z rozdziału 12.1, a z taką - wystartował.
//
//   mkmbr obraz.img megabajty [kod-startowy.bin]
//
// Na standardowe wyjście wypisuje długość partycji w sektorach (tak samo jak mkgpt).
//
// Budowa pierwszego sektora (512 bajtów):
//   bajty   0-439  kod startowy dla trybu BIOS (u nas: sam komunikat, patrz legacy.asm)
//   bajty 440-443  podpis dysku (dowolna liczba)
//   bajty 446-509  cztery wpisy tablicy partycji po 16 bajtów
//   bajty 510-511  znacznik 0x55 0xAA
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <time.h>

#define SECTOR 512
#define PARTITION_START 2048        // 1 MB: to samo wyrównanie co w obrazie z tablicą GPT

// PARTYCJA DZIENNIKA (rozdział 13.2): ostatnie 2 MB obrazu. Nie ma w niej systemu plików - jądro
// pisze tam dziennik wprost do sektorów. Pierwszy sektor to nagłówek z pieczęcią; jądro nie zapisze
// niczego na pamięci, na której takiej partycji z taką pieczęcią nie znajdzie (patrz src/usbdisk.c).
#define LOG_SECTORS     4096        // 2 MB
#define LOG_SLOTS       8           // Osiem "szuflad": tyle ostatnich startów zostaje na pamięci
#define LOG_SLOT_SECTORS 500        // Po 250 KB tekstu na start

static void put32(uint8_t* p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }

int main(int argc, char** argv) {
    if (argc < 3) { fprintf(stderr, "użycie: mkmbr obraz.img megabajty [kod-startowy.bin]\n"); return 1; }
    uint64_t megabytes = strtoull(argv[2], 0, 10);
    if (megabytes < 40 || megabytes > 2000000) { fprintf(stderr, "mkmbr: rozmiar od 40 MB do 2 TB\n"); return 1; }
    uint64_t sectors = megabytes * 1024 * 1024 / SECTOR;
    uint32_t partition_sectors = (uint32_t)(sectors - PARTITION_START - LOG_SECTORS);
    uint32_t log_start = PARTITION_START + partition_sectors;

    uint8_t mbr[SECTOR];
    memset(mbr, 0, sizeof(mbr));
    if (argc > 3) {
        FILE* code = fopen(argv[3], "rb");
        if (!code) { perror(argv[3]); return 1; }
        size_t n = fread(mbr, 1, 440, code);        // Najwyżej 440 bajtów: dalej są pola tablicy
        fclose(code);
        (void)n;
    }
    put32(mbr + 440, (uint32_t)time(0));            // Podpis dysku

    // Jedyny wpis. Pola "głowica/sektor/cylinder" pochodzą z czasów, gdy dyski adresowano geometrią;
    // dziś wpisuje się w nie wartości największe z możliwych ("nie mieści się"), a liczą się pola LBA.
    uint8_t* entry = mbr + 446;
    entry[0] = 0x00;                                // Znacznik "partycja startowa" - UEFI go nie potrzebuje
    entry[1] = 0xFE; entry[2] = 0xFF; entry[3] = 0xFF;
    entry[4] = 0x0C;                                // Rodzaj partycji: FAT32 adresowany przez LBA
    entry[5] = 0xFE; entry[6] = 0xFF; entry[7] = 0xFF;
    put32(entry + 8, PARTITION_START);              // Pierwszy sektor partycji
    put32(entry + 12, partition_sectors);           // Liczba sektorów

    // Drugi wpis: partycja dziennika. Rodzaj 0xDA - "dane bez systemu plików"
    entry = mbr + 446 + 16;
    entry[1] = 0xFE; entry[2] = 0xFF; entry[3] = 0xFF;
    entry[4] = 0xDA;
    entry[5] = 0xFE; entry[6] = 0xFF; entry[7] = 0xFF;
    put32(entry + 8, log_start);
    put32(entry + 12, LOG_SECTORS);
    mbr[510] = 0x55; mbr[511] = 0xAA;

    FILE* f = fopen(argv[1], "wb");
    if (!f) { perror(argv[1]); return 1; }
    fwrite(mbr, 1, SECTOR, f);

    // Nagłówek partycji dziennika: pieczęć, liczba i rozmiar szuflad; liczniki zaczynają od zera
    uint8_t header[SECTOR];
    memset(header, 0, sizeof(header));
    memcpy(header, "ASCIIEMPIRE-LOG1", 16);
    put32(header + 16, LOG_SLOTS);
    put32(header + 20, LOG_SLOT_SECTORS);
    if (fseek(f, (long)log_start * SECTOR, SEEK_SET) != 0 || fwrite(header, 1, SECTOR, f) != SECTOR) { perror("zapis"); return 1; }
    if (fseek(f, (long)(sectors * SECTOR - 1), SEEK_SET) != 0 || fputc(0, f) == EOF) { perror("zapis"); return 1; }
    fclose(f);

    fprintf(stderr, "mkmbr: %s, %llu MB, partycja FAT32: sektory %u-%u, partycja dziennika: sektory %u-%llu\n", argv[1],
            (unsigned long long)megabytes, PARTITION_START, log_start - 1, log_start, (unsigned long long)sectors - 1);
    printf("%u\n", partition_sectors);
    return 0;
}
