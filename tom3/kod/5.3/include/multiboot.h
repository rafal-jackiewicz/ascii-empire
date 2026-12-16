// --- PLIK: include/multiboot.h ---
// Struktura, którą GRUB zostawia jądru (specyfikacja Multiboot, wersja 1)
#ifndef MULTIBOOT_H_INCLUDED
#define MULTIBOOT_H_INCLUDED

#define MULTIBOOT_BOOTLOADER_MAGIC 0x2BADB002   // Tę liczbę GRUB zostawia w rejestrze EAX

// Bity pola 'flags': które części struktury są wypełnione
#define MBI_FLAG_MEMORY      (1 << 0)    // mem_lower, mem_upper
#define MBI_FLAG_CMDLINE     (1 << 2)    // cmdline
#define MBI_FLAG_MODS        (1 << 3)    // mods_count, mods_addr
#define MBI_FLAG_MMAP        (1 << 6)    // mmap_length, mmap_addr
#define MBI_FLAG_LOADER_NAME (1 << 9)    // boot_loader_name
#define MBI_FLAG_FRAMEBUFFER (1 << 12)   // framebuffer_*

typedef struct {
    unsigned int flags;
    unsigned int mem_lower;          // Pamięć poniżej 1 MB (w kilobajtach)
    unsigned int mem_upper;          // Pamięć powyżej 1 MB (w kilobajtach)
    unsigned int boot_device;
    unsigned int cmdline;            // Adres napisu z parametrami startowymi
    unsigned int mods_count;
    unsigned int mods_addr;
    unsigned int syms[4];
    unsigned int mmap_length;        // Rozmiar mapy pamięci w bajtach
    unsigned int mmap_addr;          // Adres mapy pamięci
    unsigned int drives_length;
    unsigned int drives_addr;
    unsigned int config_table;
    unsigned int boot_loader_name;   // Adres napisu z nazwą programu rozruchowego
    unsigned int apm_table;
    unsigned int vbe_control_info;
    unsigned int vbe_mode_info;
    unsigned short vbe_mode;
    unsigned short vbe_interface_seg;
    unsigned short vbe_interface_off;
    unsigned short vbe_interface_len;
    unsigned long long framebuffer_addr;   // Adres bufora ramki (64 bity!)
    unsigned int framebuffer_pitch;        // Ile bajtów zajmuje jedna linia ekranu
    unsigned int framebuffer_width;
    unsigned int framebuffer_height;
    unsigned char framebuffer_bpp;         // Bitów na piksel
    unsigned char framebuffer_type;        // 1 = tryb graficzny RGB
    // UWAGA, pułapka: w oryginalnym nagłówku Multiboot dalsze pola są UNIĄ, której jeden z wariantów
    // zaczyna się liczbą 32-bitową. Kompilator wyrównuje więc całą unię do granicy 4 bajtów i po dwóch
    // jednobajtowych polach powyżej zostają dwa bajty odstępu. Nasza struktura jest 'packed', więc
    // odstęp musimy wpisać sami - bez niego wszystkie składowe czytalibyśmy przesunięte o dwa bajty.
    unsigned short alignment_gap;
    // Dla trybów RGB: położenie (numer najmłodszego bitu) i rozmiar każdej składowej koloru, po kolei:
    // czerwona, zielona, niebieska. Na przykład 16,8, 8,8, 0,8 to znane nam 0x00RRGGBB.
    unsigned char color_info[6];
} __attribute__((packed)) MultibootInfo;

// Jeden wpis mapy pamięci
typedef struct {
    unsigned int size;               // Rozmiar wpisu (nie licząc tego pola)
    unsigned long long base;         // Początek obszaru
    unsigned long long length;       // Długość obszaru
    unsigned int type;               // 1 = wolna pamięć RAM, inne = zarezerwowane
} __attribute__((packed)) MultibootMmapEntry;

// Opis jednego modułu wczytanego przez GRUB
typedef struct {
    unsigned int mod_start;          // Adres fizyczny pierwszego bajtu pliku
    unsigned int mod_end;            // Adres fizyczny tuż za ostatnim bajtem
    unsigned int string;             // Adres napisu z opisem modułu (z pliku grub.cfg)
    unsigned int reserved;
} __attribute__((packed)) MultibootModule;

#endif
