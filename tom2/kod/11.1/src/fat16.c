// --- PLIK: src/fat16.c ---
// System plików FAT16 w wersji z tomu 1, uogólniony na dowolną nazwę pliku i podpięty pod VFS.
// Nadal umie niewiele: tylko katalog główny i tylko pliki mieszczące się w jednym klastrze.
// To wystarczy, by pokazać, jak sterownik "wpina się" w VFS; pełny FAT napiszemy w rozdziale 11.2.

#include "ata.h"
#include "vfs.h"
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

// Czy wpis katalogu nosi podaną nazwę (11 znaków w formacie 8.3)?
static int fat_name_matches(FAT_DirEntry* entry, const unsigned char* name83) {
    for (int i = 0; i < 8; i++) if (entry->name[i] != name83[i]) return 0;
    for (int i = 0; i < 3; i++) if (entry->ext[i] != name83[8 + i]) return 0;
    return 1;
}

// Zamienia "save1.sav" na 11 znaków "SAVE1   SAV": wielkie litery, dopełnienie spacjami, bez kropki.
// Zwraca 0, gdy nazwa nie mieści się w formacie 8.3.
static int fat_make_name(const char* text, unsigned char* name83) {
    for (int i = 0; i < 11; i++) name83[i] = ' ';
    int position = 0;
    for (const char* p = text; *p != 0; p++) {
        if (*p == '.') {
            if (position > 8) return 0;         // Druga kropka
            position = 8;
            continue;
        }
        if (position == 11 || (position == 8 && p[-1] != '.')) return 0;    // Za długa nazwa albo rozszerzenie
        char c = *p;
        if (c >= 'a' && c <= 'z') c -= 32;
        name83[position++] = (unsigned char)c;
    }
    return name83[0] != ' ';
}

// Zamienia wpis katalogu z powrotem na czytelną nazwę "SAVE1.SAV"
static void fat_readable_name(FAT_DirEntry* entry, char* text) {
    int length = 0;
    for (int i = 0; i < 8 && entry->name[i] != ' '; i++) text[length++] = (char)entry->name[i];
    if (entry->ext[0] != ' ') {
        text[length++] = '.';
        for (int i = 0; i < 3 && entry->ext[i] != ' '; i++) text[length++] = (char)entry->ext[i];
    }
    text[length] = 0;
}

// Przeszukuje Katalog Główny. Jeśli znajdzie plik o podanej nazwie, zwraca 1.
// Jeśli pliku nie ma, ale jest wolne miejsce na nowy wpis, zwraca 2.
// W obu przypadkach wynik ląduje w (*sector, *index), a sektor katalogu zostaje w dir_buffer.
// Zwraca 0, gdy nie ma ani pliku, ani wolnego miejsca (albo dysk zawiódł).
static int fat_find(const unsigned char* name83, unsigned int* sector, int* index) {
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
            if (fat_name_matches(&entries[i], name83)) {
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
static unsigned short fat_alloc_cluster() {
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

// =====================================================================
// PIĘĆ FUNKCJI DLA VFS
// W tablicy 'data' otwartego pliku pamiętamy trzy rzeczy:
//   data[0] = pierwszy sektor klastra z danymi,
//   data[1] = sektor katalogu, w którym leży wpis pliku,  data[2] = numer wpisu w tym sektorze.
// =====================================================================

static int fat16_open(FileSystem* fs, const char* path, int flags, File* file) {
    (void)fs;
    unsigned char name83[11];
    if (!fat_gotowy || path[0] != '/' || !fat_make_name(path + 1, name83)) return 0;

    unsigned int dir_sector;
    int index;
    int result = fat_find(name83, &dir_sector, &index);
    if (result == 0) return 0;
    FAT_DirEntry* entry = &((FAT_DirEntry*)dir_buffer)[index];

    if (result == 2) {
        // Pliku nie ma. Jeśli nie proszono o utworzenie - koniec.
        if (!(flags & O_CREATE)) return 0;

        // Rezerwujemy klaster i wypełniamy nowy wpis w katalogu
        unsigned short cluster = fat_alloc_cluster();
        if (cluster == 0) return 0;
        if (!ata_lba_read(dir_sector, dir_buffer)) return 0;    // fat_alloc_cluster nie rusza dir_buffer, ale lepiej mieć pewność
        for (int i = 0; i < 8; i++) entry->name[i] = name83[i];
        for (int i = 0; i < 3; i++) entry->ext[i] = name83[8 + i];
        entry->attributes = 0x20; // Zwykły plik
        for (int i = 0; i < 10; i++) entry->reserved[i] = 0;
        entry->time = (12 << 11);                            // Godzina 12:00:00
        entry->date = ((2026 - 1980) << 9) | (1 << 5) | 1;   // Data 2026-01-01
        entry->start_cluster = cluster;
        entry->file_size = 0;
        if (!ata_lba_write(dir_sector, dir_buffer)) return 0;
    }
    if (entry->start_cluster < 2) return 0;     // Uszkodzony wpis - nie ryzykujemy

    file->size = entry->file_size;
    file->data[0] = data_start_sector + (entry->start_cluster - 2) * sectors_per_cluster;
    file->data[1] = dir_sector;
    file->data[2] = (unsigned int)index;
    return 1;
}

static int fat16_read(File* file, void* buffer, unsigned int size) {
    unsigned char* destination = (unsigned char*)buffer;
    unsigned int limit = sectors_per_cluster * 512;     // Ta wersja zna tylko pierwszy klaster pliku
    if (file->size < limit) limit = file->size;

    unsigned int count = 0;
    while (count < size && file->position < limit) {
        // Czytamy sektor, w którym leży bieżąca pozycja, i wybieramy z niego potrzebne bajty
        if (!ata_lba_read(file->data[0] + file->position / 512, sector_buffer)) break;
        unsigned char* box = (unsigned char*)sector_buffer;
        unsigned int offset = file->position % 512;
        while (offset < 512 && count < size && file->position < limit) {
            destination[count++] = box[offset++];
            file->position++;
        }
    }
    return (int)count;
}

static int fat16_write(File* file, const void* buffer, unsigned int size) {
    const unsigned char* source = (const unsigned char*)buffer;
    unsigned int limit = sectors_per_cluster * 512;     // Plik nie może wyjść poza swój jedyny klaster

    unsigned int count = 0;
    while (count < size && file->position < limit) {
        // Zapis części sektora: najpierw go czytamy, podmieniamy fragment i zapisujemy całość
        unsigned int sector = file->data[0] + file->position / 512;
        if (!ata_lba_read(sector, sector_buffer)) break;
        unsigned char* box = (unsigned char*)sector_buffer;
        unsigned int offset = file->position % 512;
        while (offset < 512 && count < size && file->position < limit) {
            box[offset++] = source[count++];
            file->position++;
        }
        if (!ata_lba_write(sector, sector_buffer)) break;
    }
    if (file->position > file->size) file->size = file->position;
    return (int)count;
}

static void fat16_close(File* file) {
    if (!(file->flags & O_WRITE)) return;

    // Plik był otwarty do zapisu: wpisujemy do katalogu jego aktualny rozmiar
    if (!ata_lba_read(file->data[1], dir_buffer)) return;
    FAT_DirEntry* entry = &((FAT_DirEntry*)dir_buffer)[file->data[2]];
    entry->file_size = file->size;
    ata_lba_write(file->data[1], dir_buffer);
}

static int fat16_readdir(FileSystem* fs, const char* path, int index, DirEntry* out) {
    (void)fs;
    if (!fat_gotowy || path[0] != '/' || path[1] != 0) return 0;    // Znamy tylko katalog główny

    int seen = 0;
    for (unsigned int s = 0; s < root_dir_sectors; s++) {
        if (!ata_lba_read(root_dir_start_sector + s, dir_buffer)) return 0;
        FAT_DirEntry* entries = (FAT_DirEntry*)dir_buffer;
        for (int i = 0; i < 16; i++) {
            unsigned char first = entries[i].name[0];
            if (first == 0x00) return 0;                            // Koniec katalogu
            if (first == 0xE5) continue;                            // Wpis usunięty
            if (entries[i].attributes & 0x08) continue;             // Etykieta dysku albo kawałek długiej nazwy
            if (seen++ != index) continue;
            fat_readable_name(&entries[i], out->name);
            out->size = entries[i].file_size;
            out->is_directory = (entries[i].attributes & 0x10) != 0;
            return 1;
        }
    }
    return 0;
}

static const FileSystemOps fat16_ops = { fat16_open, fat16_read, fat16_write, fat16_close, fat16_readdir };

FileSystem fat16_fs = { "fat16", &fat16_ops };
