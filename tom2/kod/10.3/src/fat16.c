// --- PLIK: src/fat16.c ---
// System plików FAT16: plik SAVE1.SAV

#include "ata.h"
#include "fat16.h"

// Skrzynka transportowa Magazyniera: dokładnie jeden sektor (256 słów = 512 bajtów).
unsigned short sector_buffer[256];

// =====================================================================
// KORPORACYJNY KATALOG (System plików FAT16)
// =====================================================================

// Kompletna struktura BIOS Parameter Block (Sektor 0 Dysku)
typedef struct {
    unsigned char jmp[3];               // Kod skoku dla maszyn x86
    char oem_id[8];                     // Nazwa narzędzia, które sformatowało dysk
    unsigned short bytes_per_sector;    // Domyślnie 512
    unsigned char sectors_per_cluster;  // Iloma sektorami zarządza jeden klaster
    unsigned short reserved_sectors;    // Ilość sektorów zarezerwowanych przed tablicą FAT
    unsigned char num_fats;             // Ilość tablic FAT (zazwyczaj 2)
    unsigned short root_dir_entries;    // Maksymalna ilość plików w głównym folderze (często 512)
    unsigned short total_sectors_short; // Ilość sektorów (dla małych dysków)
    unsigned char media_descriptor;     // Typ nośnika (np. 0xF8 dla twardego dysku)
    unsigned short fat_size_sectors;    // Ile sektorów ma jedna tablica FAT
    unsigned short sectors_per_track;   // Geometria
    unsigned short num_heads;           // Geometria głowic
    unsigned int hidden_sectors;        // Sektory ukryte przed partycją
    unsigned int total_sectors_long;    // Ilość sektorów (dla dużych dysków)

    // Specyficzne rozszerzenia systemu FAT16:
    unsigned char drive_number;         // Kod dysku używany w przerwaniach BIOS
    unsigned char reserved1;            // Nieużywane
    unsigned char boot_signature;       // Sygnatura rozszerzenia (0x29)
    unsigned int volume_id;             // Seryjny numer partycji
    char volume_label[11];              // Nazwa dysku (np. "ASCIIEMPIRE")
    char file_system_type[8];           // Tekst "FAT16   "
    // Od tego momentu zaczyna się surowy kod bootloadera
} __attribute__((packed)) FAT_BPB;

// Kompletny wpis w Głównym Folderze (Root Directory Entry - dokładnie 32 bajty!)
typedef struct {
    unsigned char name[8];        // Nazwa pliku: 8 znaków, dopełniona spacjami (bez kropki!)
    unsigned char ext[3];         // Rozszerzenie pliku: 3 znaki
    unsigned char attributes;     // Flagi (np. 0x20 oznacza zwykły plik archiwalny)
    unsigned char reserved[10];   // Zarezerwowane (m.in. dla Windows NT)
    unsigned short time;          // Czas modyfikacji pliku
    unsigned short date;          // Data modyfikacji pliku
    unsigned short start_cluster; // Numer pierwszego klastra z danymi (TUTAJ LEŻY NASZ SAVE!)
    unsigned int file_size;       // Dokładny rozmiar pliku w bajtach
} __attribute__((packed)) FAT_DirEntry;

// Zmienne operacyjne obliczone z BPB
int fat_gotowy = 0;                  // 1 = na dysku jest poprawny wolumin FAT16
unsigned int fat_start_sector;       // Pierwszy sektor pierwszej tablicy FAT
unsigned int fat_size_sectors;       // Rozmiar jednej tablicy FAT
unsigned int fat_count;              // Ile jest kopii tablicy FAT
unsigned int root_dir_start_sector;  // Pierwszy sektor Katalogu Głównego
unsigned int root_dir_sectors;       // Ile sektorów zajmuje Katalog Główny
unsigned int data_start_sector;      // Pierwszy sektor obszaru danych (klaster nr 2)
unsigned int sectors_per_cluster;

unsigned short dir_buffer[256];      // Skrzynka na jeden sektor katalogu
unsigned short fat_buffer[256];      // Skrzynka na jeden sektor tablicy FAT (256 wpisów po 16 bitów)

// Nazwa naszego pliku w formacie 8.3: "SAVE1   " + "SAV"
unsigned char save_name[11] = { 'S','A','V','E','1',' ',' ',' ', 'S','A','V' };

// Inicjacja, która uczy system czytać katalogi świata!
void init_fat16() {
    fat_gotowy = 0;

    // Z pomocą sterownika ATA z Rozdziału 8 pobieramy sektor zerowy
    if (!ata_lba_read(0, sector_buffer)) return;

    FAT_BPB* bpb = (FAT_BPB*)sector_buffer;
    unsigned char* raw = (unsigned char*)sector_buffer;

    // KONTROLA BEZPIECZEŃSTWA: zanim cokolwiek zapiszemy, upewniamy się, że to NAPRAWDĘ FAT16.
    // Na niesformatowanym dysku te pola to zera lub śmieci, a zapis według śmieciowej
    // matematyki zniszczyłby przypadkowe sektory!
    if (raw[510] != 0x55 || raw[511] != 0xAA) return;          // Brak pieczęci sektora rozruchowego
    if (bpb->bytes_per_sector != 512) return;
    if (bpb->sectors_per_cluster == 0 || bpb->num_fats == 0) return;
    if (bpb->fat_size_sectors == 0 || bpb->root_dir_entries == 0) return;
    if (bpb->file_system_type[0] != 'F' || bpb->file_system_type[1] != 'A' ||
        bpb->file_system_type[2] != 'T' || bpb->file_system_type[3] != '1' ||
        bpb->file_system_type[4] != '6') return;

    // Bezwzględna matematyka wyliczająca dokładne adresy obszarów na każdym znormalizowanym dysku!
    sectors_per_cluster = bpb->sectors_per_cluster;
    fat_start_sector = bpb->reserved_sectors;
    fat_size_sectors = bpb->fat_size_sectors;
    fat_count = bpb->num_fats;
    root_dir_start_sector = fat_start_sector + (fat_count * fat_size_sectors);

    // Wpis pliku to 32 bajty. Obliczamy ile sektorów zajmuje cały katalog główny (zaokrąglając w górę)
    root_dir_sectors = (bpb->root_dir_entries * 32 + 511) / 512;
    data_start_sector = root_dir_start_sector + root_dir_sectors;

    fat_gotowy = 1;
}

// Czy wpis katalogu nosi nazwę SAVE1.SAV?
int fat_is_save_entry(FAT_DirEntry* entry) {
    for (int i = 0; i < 8; i++) if (entry->name[i] != save_name[i]) return 0;
    for (int i = 0; i < 3; i++) if (entry->ext[i] != save_name[8 + i]) return 0;
    return 1;
}

// Przeszukuje Katalog Główny. Jeśli znajdzie SAVE1.SAV, zwraca 1.
// Jeśli pliku nie ma, ale jest wolne miejsce na nowy wpis, zwraca 2.
// W obu przypadkach wynik ląduje w (*sector, *index), a sektor katalogu zostaje w dir_buffer.
// Zwraca 0, gdy nie ma ani pliku, ani wolnego miejsca (albo dysk zawiódł).
int fat_find_save(unsigned int* sector, int* index) {
    int free_found = 0;
    unsigned int free_sector = 0;
    int free_index = 0;

    for (unsigned int s = 0; s < root_dir_sectors; s++) {
        if (!ata_lba_read(root_dir_start_sector + s, dir_buffer)) return 0;
        FAT_DirEntry* entries = (FAT_DirEntry*)dir_buffer;

        // 16 wpisów po 32 bajty = 512 bajtów sektora
        for (int i = 0; i < 16; i++) {
            unsigned char first = entries[i].name[0];

            // Znak 0x00 (nigdy nieużywany) lub 0xE5 (usunięty plik) oznacza wolne miejsce
            if (first == 0x00 || first == 0xE5) {
                if (!free_found) { free_found = 1; free_sector = root_dir_start_sector + s; free_index = i; }
                if (first == 0x00) goto koniec_szukania; // Za wpisem 0x00 nie ma już nic więcej
                continue;
            }
            if (fat_is_save_entry(&entries[i])) {
                *sector = root_dir_start_sector + s;
                *index = i;
                return 1;
            }
        }
    }

koniec_szukania:
    if (!free_found) return 0;
    if (!ata_lba_read(free_sector, dir_buffer)) return 0; // Wracamy do sektora z wolnym wpisem
    *sector = free_sector;
    *index = free_index;
    return 2;
}

// Szuka wolnego klastra (wpis 0x0000 w tablicy FAT) i od razu go rezerwuje, wpisując
// 0xFFFF ("ostatni klaster pliku") do WSZYSTKICH kopii tablicy FAT. Zwraca numer klastra lub 0.
// Dla prostoty przeglądamy tylko pierwszy sektor tablicy (klastry 2..255).
unsigned short fat_alloc_cluster() {
    if (!ata_lba_read(fat_start_sector, fat_buffer)) return 0;

    for (int cluster = 2; cluster < 256; cluster++) {
        if (fat_buffer[cluster] == 0x0000) {
            fat_buffer[cluster] = 0xFFFF;
            for (unsigned int copy = 0; copy < fat_count; copy++) {
                if (!ata_lba_write(fat_start_sector + copy * fat_size_sectors, fat_buffer)) return 0;
            }
            return (unsigned short)cluster;
        }
    }
    return 0; // Brak wolnych klastrów w pierwszym sektorze tablicy
}

// Zrzucanie gry do prawdziwego pliku SAVE1.SAV w systemie FAT16. Zwraca 1, gdy się udało.
int save_game_fat16(GameState* state_to_save) {
    if (!fat_gotowy) return 0;

    unsigned int dir_sector;
    int index;
    int result = fat_find_save(&dir_sector, &index);
    if (result == 0) return 0;

    FAT_DirEntry* entry = &((FAT_DirEntry*)dir_buffer)[index];

    if (result == 2) {
        // Pliku jeszcze nie ma: rezerwujemy klaster i wypełniamy nowy wpis w katalogu
        unsigned short cluster = fat_alloc_cluster();
        if (cluster == 0) return 0;

        // Format 8.3. Krótkie nazwy muszą być wyrównane spacjami!
        for (int i = 0; i < 8; i++) entry->name[i] = save_name[i];
        for (int i = 0; i < 3; i++) entry->ext[i] = save_name[8 + i];
        entry->attributes = 0x20; // Zwykły plik
        for (int i = 0; i < 10; i++) entry->reserved[i] = 0;
        entry->time = (12 << 11);                            // Godzina 12:00:00
        entry->date = ((2026 - 1980) << 9) | (1 << 5) | 1;   // Data 2026-01-01
        entry->start_cluster = cluster;
    }
    entry->file_size = sizeof(GameState);
    unsigned short cluster = entry->start_cluster;
    if (cluster < 2) return 0; // Uszkodzony wpis - nie ryzykujemy

    // Zapisujemy zmodyfikowany spis plików na dysk
    if (!ata_lba_write(dir_sector, dir_buffer)) return 0;

    // Pakujemy stan gry do skrzynki (reszta sektora to zera)...
    unsigned char* box = (unsigned char*)sector_buffer;
    unsigned char* src = (unsigned char*)state_to_save;
    for (int i = 0; i < 512; i++) box[i] = (i < (int)sizeof(GameState)) ? src[i] : 0;

    // ...i ostateczny krok: zrzucenie paczki na prawidłowy teren klastra w obszarze danych!
    // Klastry numeruje się od 2, stąd (cluster - 2).
    unsigned int target_sector = data_start_sector + (cluster - 2) * sectors_per_cluster;
    return ata_lba_write(target_sector, sector_buffer);
}

// Odczyt gry z pliku SAVE1.SAV. Zwraca 1, gdy plik istnieje i ma naszą pieczęć.
int load_game_fat16(GameState* state_to_load) {
    if (!fat_gotowy) return 0;

    unsigned int dir_sector;
    int index;
    if (fat_find_save(&dir_sector, &index) != 1) return 0; // Pliku nie ma

    FAT_DirEntry* entry = &((FAT_DirEntry*)dir_buffer)[index];
    if (entry->start_cluster < 2 || entry->file_size < sizeof(GameState)) return 0;

    unsigned int target_sector = data_start_sector + (entry->start_cluster - 2) * sectors_per_cluster;
    if (!ata_lba_read(target_sector, sector_buffer)) return 0;

    // Wyjmujemy ze skrzynki dokładnie tyle bajtów, ile ma struktura - do tymczasowej kopii
    GameState loaded;
    unsigned char* box = (unsigned char*)sector_buffer;
    unsigned char* dst = (unsigned char*)&loaded;
    for (int i = 0; i < (int)sizeof(GameState); i++) dst[i] = box[i];

    if (loaded.magic_number != 0x415343) return 0; // To nie nasza gra!
    *state_to_load = loaded;
    return 1;
}
