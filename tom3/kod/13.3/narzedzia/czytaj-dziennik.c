// --- PLIK: narzedzia/czytaj-dziennik.c ---
// Program dla Linuksa (nie dla naszego jądra): wyjmuje list z butelki, czyli czyta dziennik jądra
// zapisany na pamięci USB przez src/usbdisk.c (rozdział 13.2).
//
//   czytaj-dziennik plik            - spis zapisanych startów i treść NAJNOWSZEGO
//   czytaj-dziennik plik wszystkie  - treść wszystkich startów, od najstarszego
//   czytaj-dziennik plik N          - treść startu numer N
//
// "plik" to obraz całej pamięci (build/pendrive-mbr.img albo kopia urządzenia zrobiona poleceniem dd)
// albo kopia samej partycji dziennika. Program rozpoznaje to sam: w pierwszym przypadku szuka
// w tablicy MBR partycji rodzaju 0xDA, w drugim plik zaczyna się od pieczęci.
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>

#define SECTOR 512
#define MAGIC "ASCIIEMPIRE-LOG1"
#define MAX_SLOTS 16

static uint32_t get32(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }

int main(int argc, char** argv) {
    if (argc < 2) { fprintf(stderr, "użycie: czytaj-dziennik plik [wszystkie | numer-startu]\n"); return 1; }
    FILE* f = fopen(argv[1], "rb");
    if (!f) { perror(argv[1]); return 1; }
    uint8_t sector[SECTOR];
    if (fread(sector, 1, SECTOR, f) != SECTOR) { fprintf(stderr, "czytaj-dziennik: plik krótszy niż jeden sektor\n"); return 1; }

    // Gdzie zaczyna się partycja dziennika?
    long long base = -1;
    if (memcmp(sector, MAGIC, 16) == 0) base = 0;
    else if (sector[510] == 0x55 && sector[511] == 0xAA) {
        for (int i = 0; i < 4; i++) if (sector[446 + i * 16 + 4] == 0xDA) base = (long long)get32(sector + 446 + i * 16 + 8) * SECTOR;
    }
    if (base < 0) { fprintf(stderr, "czytaj-dziennik: nie widzę ani pieczęci, ani partycji rodzaju 0xDA\n"); return 1; }
    if (fseek(f, (long)base, SEEK_SET) != 0 || fread(sector, 1, SECTOR, f) != SECTOR || memcmp(sector, MAGIC, 16) != 0) {
        fprintf(stderr, "czytaj-dziennik: partycja jest, ale nie zaczyna się pieczęcią \"%s\"\n", MAGIC); return 1;
    }
    uint32_t slot_count = get32(sector + 16), slot_sectors = get32(sector + 20), next = get32(sector + 24), boots = get32(sector + 28);
    if (slot_count == 0 || slot_count > MAX_SLOTS || slot_sectors == 0) { fprintf(stderr, "czytaj-dziennik: nagłówek uszkodzony\n"); return 1; }

    uint32_t number[MAX_SLOTS], bytes[MAX_SLOTS], newest = 0;
    fprintf(stderr, "Dziennik na pamięci: %u szuflad po %u KB, zapisanych startów dotąd: %u, następny trafi do szuflady %u\n",
            slot_count, slot_sectors / 2, boots, next % slot_count);
    for (uint32_t i = 0; i < slot_count; i++) {
        number[i] = get32(sector + 64 + i * 8); bytes[i] = get32(sector + 64 + i * 8 + 4);
        if (number[i] > newest) newest = number[i];
        if (number[i] != 0) fprintf(stderr, "  szuflada %u: start nr %u, %u bajtów\n", i, number[i], bytes[i]);
    }
    if (newest == 0) { fprintf(stderr, "Żaden start nie zapisał jeszcze dziennika.\n"); return 0; }

    int all = argc > 2 && strcmp(argv[2], "wszystkie") == 0;
    uint32_t wanted = (argc > 2 && !all) ? (uint32_t)strtoul(argv[2], 0, 10) : newest;
    for (uint32_t n = all ? 1 : wanted; n <= (all ? newest : wanted); n++) {
        for (uint32_t i = 0; i < slot_count; i++) {
            if (number[i] != n) continue;
            uint32_t length = bytes[i] > slot_sectors * SECTOR ? slot_sectors * SECTOR : bytes[i];
            char* text = malloc(length + 1);
            if (fseek(f, (long)(base + (1 + (long long)i * slot_sectors) * SECTOR), SEEK_SET) != 0 || fread(text, 1, length, f) != length) {
                fprintf(stderr, "czytaj-dziennik: plik kończy się przed końcem szuflady %u\n", i); return 1;
            }
            printf("===== start nr %u (szuflada %u, %u bajtów) =====\n", n, i, length);
            fwrite(text, 1, length, stdout);
            if (length > 0 && text[length - 1] != '\n') printf("\n");
            free(text);
        }
    }
    fclose(f);
    return 0;
}
