// --- PLIK: narzedzia/mkgpt.c ---
// Program dla komputera GOSPODARZA (zwykły program Linuksa, nie część jądra): tworzy plik
// obrazu dysku z tablicą partycji GPT i jedną partycją - partycją systemową EFI (ESP).
//
//   build/mkgpt build/pendrive.img 64        (obraz 64 MB)
//
// Po co nam to? Obraz build/esp.img z rozdziału 11 to "goły" system plików FAT, bez tablicy
// partycji - coś jak dyskietka. OVMF taki dysk przyjmuje; czy przyjmie go firmware prawdziwego
// komputera, zależy od producenta. Dysk z tablicą partycji i partycją typu "EFI System" to układ,
// który specyfikacja UEFI opisuje wprost. Wygląda tak (sektor = 512 bajtów):
//
//   sektor 0            ochronny MBR  - dla starych programów: "cały dysk zajęty, nie ruszać"
//   sektor 1            nagłówek GPT  - napis "EFI PART", rozmiary, sumy kontrolne
//   sektory 2-33        128 wpisów po 128 bajtów: po jednym na partycję
//   sektory 2048-...    partycja nr 1 (u nas ESP z systemem plików FAT32)
//   ostatnie 33 sektory KOPIA wpisów i KOPIA nagłówka (w odwrotnej kolejności)
//
// Program zakłada, że procesor gospodarza zapisuje liczby od najmłodszego bajtu (x86) -
// tak samo, jak wymaga tego GPT - więc struktury zapisujemy do pliku bez przestawiania bajtów.

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SECTOR           512
#define ENTRY_COUNT      128                    // Tyle wpisów ma mieć tablica (co najmniej)
#define ENTRY_SIZE       128
#define ENTRY_SECTORS    (ENTRY_COUNT * ENTRY_SIZE / SECTOR)        // 32 sektory
#define FIRST_PARTITION_LBA 2048                // 1 MB: zwyczajowe wyrównanie początku partycji

// Identyfikator GUID: 16 bajtów. Zapisywany na dysku w osobliwy sposób - pierwsze trzy pola
// od najmłodszego bajtu, dwa ostatnie "po kolei". Dlatego trzymamy go od razu jako 16 bajtów.
typedef struct { uint8_t b[16]; } Guid;

// Typ partycji "EFI System Partition": C12A7328-F81F-11D2-BA4B-00A0C93EC93B.
// Po tym numerze firmware poznaje, na której partycji szukać programów startowych.
static const Guid ESP_TYPE = { { 0x28, 0x73, 0x2A, 0xC1,  0x1F, 0xF8,  0xD2, 0x11,
                                 0xBA, 0x4B,  0x00, 0xA0, 0xC9, 0x3E, 0xC9, 0x3B } };

typedef struct {
    char     signature[8];          // "EFI PART"
    uint32_t revision;              // 0x00010000 = wersja 1.0
    uint32_t header_size;           // 92 bajty
    uint32_t header_crc32;          // Suma kontrolna nagłówka (liczona, gdy to pole = 0)
    uint32_t reserved;
    uint64_t my_lba;                // Sektor, w którym leży TEN nagłówek
    uint64_t alternate_lba;         // Sektor, w którym leży drugi egzemplarz
    uint64_t first_usable_lba;      // Pierwszy sektor, w którym wolno zacząć partycję
    uint64_t last_usable_lba;       // Ostatni sektor, w którym partycja może się skończyć
    Guid     disk_guid;             // Niepowtarzalny numer tego dysku
    uint64_t entries_lba;           // Gdzie zaczyna się tablica wpisów
    uint32_t entry_count;
    uint32_t entry_size;
    uint32_t entries_crc32;         // Suma kontrolna całej tablicy wpisów
} __attribute__((packed)) GptHeader;

typedef struct {
    Guid     type;                  // Rodzaj partycji (same zera = wpis pusty)
    Guid     unique;                // Niepowtarzalny numer tej partycji
    uint64_t first_lba;
    uint64_t last_lba;              // Ostatni sektor partycji - WŁĄCZNIE
    uint64_t attributes;
    uint16_t name[36];              // Nazwa: znaki 16-bitowe (UTF-16)
} __attribute__((packed)) GptEntry;

// Wpis w starej tablicy partycji MBR (cztery takie leżą od bajtu 446 sektora 0)
typedef struct {
    uint8_t  boot_flag;
    uint8_t  chs_first[3];          // Położenie w zapisie cylinder/głowica/sektor - relikt
    uint8_t  type;                  // 0xEE = "tu jest GPT"
    uint8_t  chs_last[3];
    uint32_t first_lba;
    uint32_t sector_count;
} __attribute__((packed)) MbrEntry;

// Suma kontrolna CRC-32 (ta sama, której używają Ethernet, zip i png). Wersja "bit po bicie":
// wolna, ale krótka - a liczymy nią kilkanaście kilobajtów.
static uint32_t crc32(const void* data, size_t length) {
    const uint8_t* p = data;
    uint32_t crc = 0xFFFFFFFF;
    for (size_t i = 0; i < length; i++) {
        crc ^= p[i];
        for (int bit = 0; bit < 8; bit++)
            crc = (crc >> 1) ^ ((crc & 1) ? 0xEDB88320 : 0);
    }
    return ~crc;
}

// Losowy identyfikator (GUID w wersji 4): 122 losowe bity i 6 bitów ustalonych
static Guid random_guid(void) {
    Guid g;
    FILE* f = fopen("/dev/urandom", "rb");
    if (!f || fread(g.b, 1, 16, f) != 16) { fprintf(stderr, "mkgpt: brak /dev/urandom\n"); exit(1); }
    fclose(f);
    g.b[7] = (uint8_t)((g.b[7] & 0x0F) | 0x40);         // Wersja 4 ("losowy")
    g.b[8] = (uint8_t)((g.b[8] & 0x3F) | 0x80);         // Wariant standardowy
    return g;
}

static void write_at(FILE* f, uint64_t lba, const void* data, size_t length) {
    if (fseek(f, (long)(lba * SECTOR), SEEK_SET) != 0 || fwrite(data, 1, length, f) != length) {
        perror("mkgpt: zapis");
        exit(1);
    }
}

int main(int argc, char** argv) {
    if (argc != 3) {
        fprintf(stderr, "Użycie: mkgpt <plik obrazu> <rozmiar w MB>\n");
        return 1;
    }
    uint64_t megabytes = strtoull(argv[2], 0, 10);
    if (megabytes < 40 || megabytes > 4096) {
        fprintf(stderr, "mkgpt: rozmiar od 40 do 4096 MB\n");
        return 1;
    }
    uint64_t total = megabytes * 1024 * 1024 / SECTOR;          // Liczba sektorów dysku
    uint64_t last = total - 1;                                  // Numer ostatniego sektora

    // --- Partycja: od 1 MB do ostatniego pełnego megabajta przed kopią tablicy ---
    uint64_t last_usable = last - ENTRY_SECTORS - 1;            // Za nim: 32 sektory wpisów + nagłówek
    uint64_t part_first = FIRST_PARTITION_LBA;
    uint64_t part_last = ((last_usable + 1) / 2048) * 2048 - 1;

    static GptEntry entries[ENTRY_COUNT];                       // "static" = same zera
    entries[0].type = ESP_TYPE;
    entries[0].unique = random_guid();
    entries[0].first_lba = part_first;
    entries[0].last_lba = part_last;
    const char* name = "ASCII Empire";
    for (int i = 0; name[i]; i++) entries[0].name[i] = (uint16_t)name[i];

    // --- Nagłówek: dwa egzemplarze, które różnią się trzema polami i sumą kontrolną ---
    GptHeader primary;
    memset(&primary, 0, sizeof(primary));
    memcpy(primary.signature, "EFI PART", 8);
    primary.revision = 0x00010000;
    primary.header_size = sizeof(GptHeader);
    primary.my_lba = 1;
    primary.alternate_lba = last;
    primary.first_usable_lba = 2 + ENTRY_SECTORS;               // 34
    primary.last_usable_lba = last_usable;
    primary.disk_guid = random_guid();
    primary.entries_lba = 2;
    primary.entry_count = ENTRY_COUNT;
    primary.entry_size = ENTRY_SIZE;
    primary.entries_crc32 = crc32(entries, sizeof(entries));

    GptHeader backup = primary;
    backup.my_lba = last;
    backup.alternate_lba = 1;
    backup.entries_lba = last - ENTRY_SECTORS;

    // Suma nagłówka obejmuje także pole z sumą tablicy wpisów - dlatego liczymy ją na końcu,
    // przy własnym polu wyzerowanym (memset wyżej).
    primary.header_crc32 = crc32(&primary, sizeof(primary));
    backup.header_crc32 = crc32(&backup, sizeof(backup));

    // --- Ochronny MBR: jedna "partycja" typu 0xEE na cały dysk ---
    uint8_t mbr[SECTOR];
    memset(mbr, 0, sizeof(mbr));
    MbrEntry guard = { 0, { 0x00, 0x02, 0x00 }, 0xEE, { 0xFF, 0xFF, 0xFF }, 1,
                       (uint32_t)(last > 0xFFFFFFFFull ? 0xFFFFFFFFull : last) };
    memcpy(mbr + 446, &guard, sizeof(guard));
    mbr[510] = 0x55;                                            // Podpis znany z tomu 1
    mbr[511] = 0xAA;

    FILE* f = fopen(argv[1], "wb");
    if (!f) { perror(argv[1]); return 1; }
    uint8_t sector[SECTOR];
    write_at(f, 0, mbr, sizeof(mbr));
    memset(sector, 0, sizeof(sector)); memcpy(sector, &primary, sizeof(primary));
    write_at(f, 1, sector, sizeof(sector));
    write_at(f, 2, entries, sizeof(entries));
    write_at(f, last - ENTRY_SECTORS, entries, sizeof(entries));
    memset(sector, 0, sizeof(sector)); memcpy(sector, &backup, sizeof(backup));
    write_at(f, last, sector, sizeof(sector));                  // Ostatni zapis nadaje plikowi rozmiar
    if (fclose(f) != 0) { perror("mkgpt: zamknięcie pliku"); return 1; }

    // Na ekran (stderr) - opis dla człowieka; na wyjście (stdout) - jedna liczba dla pliku
    // Makefile: długość partycji w sektorach. Tyle musi mieć system plików, który w niej powstanie.
    fprintf(stderr, "mkgpt: %s, %llu MB, partycja ESP: sektory %llu-%llu\n", argv[1],
            (unsigned long long)megabytes, (unsigned long long)part_first, (unsigned long long)part_last);
    printf("%llu\n", (unsigned long long)(part_last - part_first + 1));
    return 0;
}
