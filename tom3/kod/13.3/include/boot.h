// --- PLIK: include/boot.h ---
// List Polecający: wszystko, co jądro musi wiedzieć o komputerze w chwili startu.
//
// Do tej pory jądro czytało wprost strukturę Multiboot, czyli "mówiło językiem GRUB-a".
// Od rozdziału 11.2 ma dwie drogi startu - GRUB (BIOS) i nasz własny program ładujący (UEFI) -
// więc wprowadzamy jeden wspólny format. Każda droga wypełnia go po swojemu:
//   - po starcie z GRUB-a robi to samo jądro, przepisując strukturę Multiboot (src/boot.c),
//   - przy starcie z UEFI wypełnia go program ładujący (uefi/loader.c), zanim odda sterowanie.
// Ten plik dołączają OBA programy, kompilowane różnymi kompilatorami. Dlatego używa wyłącznie
// typów o tej samej wielkości wszędzie (w MinGW typ "long" ma 4 bajty, w naszym jądrze 8!)
// i nie zawiera żadnych wskaźników - same liczby i tablice stałej wielkości.
#ifndef BOOT_H_INCLUDED
#define BOOT_H_INCLUDED

#define BOOT_INFO_MAGIC   0x34365F544F4F4241ull     // Napis "ABOOT_64" czytany jako liczba
#define BOOT_ENTRY_MAGIC  0xAE64B007u               // Tę liczbę nasz program ładujący przekazuje jądru (GRUB: 0x2BADB002)
#define BOOT_HEADER_TEXT  "AEBOOT64"                // Po tym napisie program ładujący poznaje nasze jądro

// Rodzaje obszarów pamięci
#define BOOT_MEMORY_FREE      1     // Zwykły RAM do wzięcia
#define BOOT_MEMORY_RESERVED  2     // Nie ruszać (i nie pytać dlaczego)
#define BOOT_MEMORY_ACPI      3     // Tablice ACPI
#define BOOT_MEMORY_LOADER    4     // To, co wczytał program rozruchowy: jądro, moduły, ten list
#define BOOT_MEMORY_FIRMWARE  5     // Kod i dane firmware, które działają także po starcie systemu
#define BOOT_MEMORY_DEVICE    6     // Rejestry urządzeń - to w ogóle nie jest RAM

#define BOOT_MAX_REGIONS  256
#define BOOT_MAX_MODULES  48

typedef struct {
    unsigned long long base;        // Adres fizyczny początku
    unsigned long long length;      // Długość w bajtach
    unsigned int type;              // Jeden z BOOT_MEMORY_...
    unsigned int padding;
} BootMemoryRegion;

typedef struct {
    unsigned long long start;       // Adres fizyczny pierwszego bajtu pliku
    unsigned long long size;        // Rozmiar pliku w bajtach
    char name[32];                  // Nazwa, pod którą jądro ma go znać
} BootModule;

typedef struct {
    unsigned long long magic;               // BOOT_INFO_MAGIC
    char loader_name[48];                   // Kto nas wczytał
    char cmdline[64];                       // Parametry startowe (np. "safe")

    // Ekran: liniowy bufor ramki
    unsigned long long framebuffer;         // Adres fizyczny
    unsigned int width, height;             // Rozmiar w pikselach
    unsigned int pitch;                     // Bajtów na linię
    unsigned int bits_per_pixel;
    unsigned char red_position, red_size;   // Położenie (numer najmłodszego bitu) i rozmiar każdej składowej
    unsigned char green_position, green_size;
    unsigned char blue_position, blue_size;
    unsigned char padding[2];

    unsigned long long acpi_rsdp;           // Adres wskaźnika głównego ACPI; 0 = jądro ma poszukać samo (BIOS)

    // Rozdział 12.5: wizytówka firmware i znak, że mapa pamięci nie zmieściła się w całości
    char firmware_vendor[40];               // Producent firmware (pusty napis po starcie z GRUB-a)
    unsigned int firmware_revision;         // Wersja firmware: dwie liczby 16-bitowe
    unsigned int uefi_revision;             // Wersja specyfikacji UEFI: (główna << 16) | (poboczna * 10)
    unsigned int regions_dropped;           // Ile obszarów pamięci program ładujący musiał pominąć
    unsigned int reserved;

    unsigned int region_count;
    unsigned int module_count;
    BootMemoryRegion regions[BOOT_MAX_REGIONS];
    BootModule modules[BOOT_MAX_MODULES];
} BootInfo;

#endif
