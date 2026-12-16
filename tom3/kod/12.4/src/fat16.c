// --- PLIK: src/fat16.c ---
// Pełny FAT16: pliki dowolnej długości (łańcuchy klastrów), podkatalogi,
// tworzenie, dopisywanie, obcinanie i usuwanie plików, zakładanie katalogów.
// Reszta jądra nie zauważy różnicy - rozmawia z nami wyłącznie przez VFS.

#include "block.h"
#include "kprintf.h"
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

static unsigned int cluster_count;          // Ile klastrów ma obszar danych
static unsigned int cluster_bytes;          // Rozmiar klastra w bajtach

static unsigned short dir_buffer[256];      // Skrzynka na jeden sektor katalogu
static unsigned short fat_buffer[256];      // Skrzynka na jeden sektor tablicy FAT (256 wpisów po 16 bitów)
static unsigned int fat_buffer_sector = 0;  // Który sektor tablicy FAT leży teraz w skrzynce (0 = żaden)
static unsigned int alloc_hint = 2;         // Od którego klastra zacząć szukanie wolnego

// Inicjacja, która uczy system czytać katalogi świata!
void init_fat16() {
    fat_gotowy = 0;

    // Pobieramy sektor zerowy - jak wszystko od rozdziału 11.3, przez pamięć podręczną bloków
    if (!bcache_read(0, sector_buffer)) return;

    FAT_BPB* bpb = (FAT_BPB*)sector_buffer;
    unsigned char* raw = (unsigned char*)sector_buffer;

    // KONTROLA BEZPIECZEŃSTWA: zanim cokolwiek zapiszemy, upewniamy się, że to NAPRAWDĘ FAT16.
    // Na niesformatowanym dysku te pola to zera lub śmieci, a zapis według śmieciowej
    // matematyki zniszczyłby przypadkowe sektory!
    int looks_like_fat16 = raw[510] == 0x55 && raw[511] == 0xAA                 // Podpis sektora rozruchowego
        && bpb->bytes_per_sector == 512
        && bpb->sectors_per_cluster != 0 && bpb->num_fats != 0
        && bpb->fat_size_sectors != 0 && bpb->root_dir_entries != 0
        && bpb->file_system_type[0] == 'F' && bpb->file_system_type[1] == 'A'
        && bpb->file_system_type[2] == 'T' && bpb->file_system_type[3] == '1'
        && bpb->file_system_type[4] == '6';
    if (!looks_like_fat16) {
        kprintf("Dysk: w pierwszym sektorze nie ma systemu plików FAT16 - to nie nasz dysk, niczego na nim nie zapiszę\n");
        return;
    }

    // PIECZĘĆ (rozdział 12.3): sam FAT16 to za mało. Nasz dysk z grą nosi nazwę ASCIIEMPIRE
    // (nadaje ją plik Makefile opcją "-n" programu mkfs.fat). Dysku o innej nazwie nie podpinamy
    // wcale: cudzy dysk czy cudza pamięć USB też bywają sformatowane jako FAT16.
    static const char our_label[11] = { 'A','S','C','I','I','E','M','P','I','R','E' };
    for (int i = 0; i < 11; i++) {
        if (bpb->volume_label[i] != our_label[i]) {
            char label[12];
            for (int k = 0; k < 11; k++) label[k] = (bpb->volume_label[k] >= 32 && bpb->volume_label[k] < 127) ? bpb->volume_label[k] : '?';
            label[11] = 0;
            kprintf("Dysk: system plików FAT16 nosi nazwę \"%s\", a nie ASCIIEMPIRE - to nie nasz dysk, niczego na nim nie zapiszę\n", label);
            return;
        }
    }
    bcache_allow_writes(1);                 // Dopiero teraz zdejmujemy blokadę zapisu (plik bcache.c)

    // Bezwzględna matematyka wyliczająca dokładne adresy obszarów na każdym znormalizowanym dysku!
    sectors_per_cluster = bpb->sectors_per_cluster;
    fat_start_sector = bpb->reserved_sectors;
    fat_size_sectors = bpb->fat_size_sectors;
    fat_count = bpb->num_fats;
    root_dir_start_sector = fat_start_sector + (fat_count * fat_size_sectors);

    // Wpis pliku to 32 bajty. Obliczamy ile sektorów zajmuje cały katalog główny (zaokrąglając w górę)
    root_dir_sectors = (bpb->root_dir_entries * 32 + 511) / 512;
    data_start_sector = root_dir_start_sector + root_dir_sectors;

    // Ile klastrów mieści obszar danych? Numeracja zaczyna się od 2, więc ostatni ma numer cluster_count + 1.
    unsigned int total_sectors = bpb->total_sectors_short != 0 ? bpb->total_sectors_short : bpb->total_sectors_long;
    cluster_count = (total_sectors - data_start_sector) / sectors_per_cluster;
    cluster_bytes = sectors_per_cluster * 512;
    fat_buffer_sector = 0;
    alloc_hint = 2;

    fat_gotowy = 1;
}

// =====================================================================
// NAZWY
// =====================================================================

// Czy wpis katalogu nosi podaną nazwę (11 znaków w formacie 8.3)?
static int fat_name_matches(FAT_DirEntry* entry, const unsigned char* name83) {
    for (int i = 0; i < 8; i++) if (entry->name[i] != name83[i]) return 0;
    for (int i = 0; i < 3; i++) if (entry->ext[i] != name83[8 + i]) return 0;
    return 1;
}

// Zamienia "save1.sav" na 11 znaków "SAVE1   SAV": wielkie litery, dopełnienie spacjami, bez kropki.
// 'length' to liczba znaków nazwy (nazwa jest fragmentem dłuższej ścieżki i nie kończy się zerem).
// Zwraca 0, gdy nazwa nie mieści się w formacie 8.3.
static int fat_make_name(const char* text, int length, unsigned char* name83) {
    for (int i = 0; i < 11; i++) name83[i] = ' ';
    int position = 0, dot_seen = 0;
    for (int k = 0; k < length; k++) {
        char c = text[k];
        if (c == '.') {
            if (dot_seen || position == 0) return 0;    // Druga kropka albo nazwa zaczynająca się kropką
            dot_seen = 1;
            position = 8;
            continue;
        }
        if (position == 11 || (position == 8 && !dot_seen)) return 0;   // Za długa nazwa albo rozszerzenie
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

// =====================================================================
// TABLICA FAT: ŁAŃCUCHY KLASTRÓW
// Każdy klaster ma w tablicy 16-bitowy wpis: 0x0000 = wolny, 0xFFF8-0xFFFF = "jestem ostatni
// w pliku", cokolwiek innego = numer NASTĘPNEGO klastra tego samego pliku. Plik to łańcuszek.
// =====================================================================

#define FAT_FREE 0x0000
#define FAT_END  0xFFFF

static unsigned int cluster_to_sector(unsigned int cluster) {
    return data_start_sector + (cluster - 2) * sectors_per_cluster;
}

static int valid_cluster(unsigned int cluster) {
    return cluster >= 2 && cluster < cluster_count + 2;
}

// Wczytuje do skrzynki ten sektor tablicy FAT, w którym leży wpis danego klastra
// (256 wpisów na sektor). Skrzynkę pamiętamy - kolejne pytania o sąsiednie klastry są darmowe.
static int fat_load(unsigned int cluster) {
    unsigned int sector = fat_start_sector + cluster / 256;
    if (fat_buffer_sector == sector) return 1;
    if (!bcache_read(sector, fat_buffer)) { fat_buffer_sector = 0; return 0; }
    fat_buffer_sector = sector;
    return 1;
}

// Następny klaster w łańcuchu; 0 = to był ostatni (albo błąd)
static unsigned int fat_next(unsigned int cluster) {
    if (!valid_cluster(cluster) || !fat_load(cluster)) return 0;
    unsigned int next = fat_buffer[cluster % 256];
    return valid_cluster(next) ? next : 0;
}

// Wpisuje wartość do tablicy FAT - do WSZYSTKICH jej kopii
static int fat_set(unsigned int cluster, unsigned short value) {
    if (!fat_load(cluster)) return 0;
    fat_buffer[cluster % 256] = value;
    unsigned int offset = fat_buffer_sector - fat_start_sector;
    for (unsigned int copy = 0; copy < fat_count; copy++) {
        if (!bcache_write(fat_start_sector + copy * fat_size_sectors + offset, fat_buffer)) return 0;
    }
    return 1;
}

// Szuka wolnego klastra w CAŁEJ tablicy (zaczynając od miejsca, gdzie ostatnio się udało)
// i rezerwuje go jako "ostatni w pliku". Zwraca numer klastra albo 0, gdy dysk jest pełny.
static unsigned int fat_alloc_cluster() {
    for (unsigned int n = 0; n < cluster_count; n++) {
        unsigned int cluster = 2 + (alloc_hint - 2 + n) % cluster_count;
        if (!fat_load(cluster)) return 0;
        if (fat_buffer[cluster % 256] == FAT_FREE) {
            if (!fat_set(cluster, FAT_END)) return 0;
            alloc_hint = cluster + 1;
            return cluster;
        }
    }
    return 0;
}

// Zwalnia cały łańcuch zaczynający się od podanego klastra
static void fat_free_chain(unsigned int cluster) {
    while (valid_cluster(cluster)) {
        unsigned int next = fat_next(cluster);
        fat_set(cluster, FAT_FREE);
        if (cluster < alloc_hint) alloc_hint = cluster;
        cluster = next;
    }
}

// Wypełnia zerami cały klaster (nowy klaster katalogu musi być pusty)
static int zero_cluster(unsigned int cluster) {
    for (int i = 0; i < 256; i++) sector_buffer[i] = 0;
    for (unsigned int s = 0; s < sectors_per_cluster; s++) {
        if (!bcache_write(cluster_to_sector(cluster) + s, sector_buffer)) return 0;
    }
    return 1;
}

// =====================================================================
// KATALOGI
// Katalog to zwykła tablica 32-bajtowych wpisów. Katalog główny leży w stałym miejscu dysku
// i ma stały rozmiar; każdy podkatalog jest PLIKIEM (łańcuchem klastrów), którego treścią są wpisy.
// Katalog oznaczamy numerem jego pierwszego klastra; 0 = katalog główny.
// =====================================================================

#define ATTR_DIRECTORY 0x10
#define ATTR_VOLUME    0x08         // Etykieta dysku; razem z trzema innymi bitami (0x0F) = kawałek długiej nazwy
#define ATTR_ARCHIVE   0x20

// Podaje numer n-tego sektora katalogu. Zwraca 0, gdy katalog nie ma tylu sektorów.
static int dir_sector(unsigned int directory, unsigned int n, unsigned int* sector) {
    if (directory == 0) {                               // Katalog główny: stały obszar
        if (n >= root_dir_sectors) return 0;
        *sector = root_dir_start_sector + n;
        return 1;
    }
    unsigned int cluster = directory;                   // Podkatalog: idziemy po łańcuchu
    for (unsigned int skip = n / sectors_per_cluster; skip > 0; skip--) {
        cluster = fat_next(cluster);
        if (cluster == 0) return 0;
    }
    *sector = cluster_to_sector(cluster) + n % sectors_per_cluster;
    return 1;
}

// Szuka w katalogu wpisu o podanej nazwie. Zwraca 1 i położenie wpisu (sektor + numer w sektorze)
// oraz jego kopię. Sektor z wpisem zostaje w dir_buffer.
static int dir_find(unsigned int directory, const unsigned char* name83,
                    unsigned int* sector, int* index, FAT_DirEntry* copy) {
    for (unsigned int n = 0; dir_sector(directory, n, sector); n++) {
        if (!bcache_read(*sector, dir_buffer)) return 0;
        FAT_DirEntry* entries = (FAT_DirEntry*)dir_buffer;
        for (int i = 0; i < 16; i++) {
            unsigned char first = entries[i].name[0];
            if (first == 0x00) return 0;                            // Dalej nic już nie ma
            if (first == 0xE5 || (entries[i].attributes & ATTR_VOLUME)) continue;
            if (fat_name_matches(&entries[i], name83)) {
                *index = i;
                if (copy != 0) *copy = entries[i];
                return 1;
            }
        }
    }
    return 0;
}

// Szuka w katalogu wolnego miejsca na nowy wpis. Jeśli podkatalog jest pełny - wydłuża go
// o nowy, wyzerowany klaster. (Katalogu głównego wydłużyć się nie da.)
static int dir_find_free(unsigned int directory, unsigned int* sector, int* index) {
    unsigned int n;
    for (n = 0; dir_sector(directory, n, sector); n++) {
        if (!bcache_read(*sector, dir_buffer)) return 0;
        FAT_DirEntry* entries = (FAT_DirEntry*)dir_buffer;
        for (int i = 0; i < 16; i++) {
            if (entries[i].name[0] == 0x00 || entries[i].name[0] == 0xE5) {
                *index = i;
                return 1;
            }
        }
    }
    if (directory == 0) return 0;                       // Katalog główny jest pełny

    // Dopisujemy klaster na końcu łańcucha katalogu
    unsigned int last = directory;
    for (unsigned int next = fat_next(last); next != 0; next = fat_next(last)) last = next;
    unsigned int fresh = fat_alloc_cluster();
    if (fresh == 0 || !zero_cluster(fresh) || !fat_set(last, (unsigned short)fresh)) return 0;
    *sector = cluster_to_sector(fresh);
    *index = 0;
    return bcache_read(*sector, dir_buffer);
}

// Wypełnia wpis katalogu i zapisuje sektor, w którym leży (sektor musi być w dir_buffer)
static int dir_write_entry(unsigned int sector, int index, const unsigned char* name83,
                           unsigned char attributes, unsigned int first_cluster, unsigned int size) {
    FAT_DirEntry* entry = &((FAT_DirEntry*)dir_buffer)[index];
    for (int i = 0; i < 8; i++) entry->name[i] = name83[i];
    for (int i = 0; i < 3; i++) entry->ext[i] = name83[8 + i];
    entry->attributes = attributes;
    for (int i = 0; i < 10; i++) entry->reserved[i] = 0;
    entry->time = (12 << 11);                            // Godzina 12:00:00
    entry->date = ((2026 - 1980) << 9) | (1 << 5) | 1;   // Data 2026-01-01
    entry->start_cluster = (unsigned short)first_cluster;
    entry->file_size = size;
    return bcache_write(sector, dir_buffer);
}

// WĘDRÓWKA PO ŚCIEŻCE
// Rozkłada "/ZAPISY/GRA1.SAV" na katalog (tu: numer klastra katalogu ZAPISY) i ostatni człon
// (tu: "GRA1    SAV"). Dla samego "/" zwraca katalog główny i pustą nazwę (*is_root = 1).
static int walk(const char* path, unsigned int* directory, unsigned char* name83, int* is_root) {
    *directory = 0;
    *is_root = 0;
    if (path[0] != '/') return 0;
    const char* p = path + 1;
    if (*p == 0) { *is_root = 1; return 1; }

    while (1) {
        int length = 0;
        while (p[length] != 0 && p[length] != '/') length++;
        if (!fat_make_name(p, length, name83)) return 0;
        if (p[length] == 0) return 1;                   // To był ostatni człon ścieżki

        // Człon pośredni musi być katalogiem - wchodzimy do niego
        unsigned int sector;
        int index;
        FAT_DirEntry entry;
        if (!dir_find(*directory, name83, &sector, &index, &entry)) return 0;
        if (!(entry.attributes & ATTR_DIRECTORY)) return 0;
        *directory = entry.start_cluster;
        p += length + 1;
        if (*p == 0) return 0;                          // Ścieżka kończy się ukośnikiem
    }
}

// =====================================================================
// FUNKCJE DLA VFS
// Notatki sterownika w otwartym pliku:
//   data[0] = pierwszy klaster pliku (0 = plik pusty, bez klastrów)
//   data[1] = sektor katalogu z wpisem pliku       data[2] = numer wpisu w tym sektorze
//   data[3] = klaster, w którym ostatnio byliśmy   data[4] = który to z kolei klaster pliku
// Dwie ostatnie to pamięć podręczna: przy czytaniu pliku po kolei nie musimy za każdym
// razem przechodzić łańcucha od początku.
// =====================================================================

static int fat16_open(FileSystem* fs, const char* path, int flags, File* file) {
    (void)fs;
    unsigned int directory, sector;
    unsigned char name83[11];
    int is_root, index;
    FAT_DirEntry entry;
    if (!fat_gotowy || !walk(path, &directory, name83, &is_root) || is_root) return 0;

    if (dir_find(directory, name83, &sector, &index, &entry)) {
        if (entry.attributes & ATTR_DIRECTORY) return 0;        // Katalogu nie otwiera się jak pliku
        if (flags & O_TRUNC) {
            // Obcięcie: oddajemy wszystkie klastry, plik staje się pusty
            fat_free_chain(entry.start_cluster);
            if (!bcache_read(sector, dir_buffer)) return 0;
            if (!dir_write_entry(sector, index, name83, entry.attributes, 0, 0)) return 0;
            entry.start_cluster = 0;
            entry.file_size = 0;
        }
    } else {
        if (!(flags & O_CREATE)) return 0;
        // Nowy plik to na razie sam wpis w katalogu: rozmiar 0 i żadnego klastra.
        // Klastry przydzielimy dopiero wtedy, gdy ktoś coś do pliku zapisze.
        if (!dir_find_free(directory, &sector, &index)) return 0;
        if (!dir_write_entry(sector, index, name83, ATTR_ARCHIVE, 0, 0)) return 0;
        entry.start_cluster = 0;
        entry.file_size = 0;
    }

    file->size = entry.file_size;
    file->position = (flags & O_APPEND) ? file->size : 0;
    file->data[0] = entry.start_cluster;
    file->data[1] = sector;
    file->data[2] = (unsigned int)index;
    file->data[3] = entry.start_cluster;
    file->data[4] = 0;
    return 1;
}

// Znajduje klaster, w którym leży bieżąca pozycja pliku. Przy 'extend' = 1 dopisuje do łańcucha
// brakujące klastry (zapis na końcu pliku). Zwraca numer klastra albo 0.
static unsigned int cluster_for_position(File* file, int extend) {
    unsigned int wanted = file->position / cluster_bytes;       // Który z kolei klaster pliku

    if (file->data[0] == 0) {                                   // Plik nie ma jeszcze żadnego klastra
        if (!extend) return 0;
        unsigned int first = fat_alloc_cluster();
        if (first == 0) return 0;
        file->data[0] = first;
        file->data[3] = first;
        file->data[4] = 0;
    }
    if (wanted < file->data[4]) {                               // Cofnęliśmy się: zaczynamy od początku łańcucha
        file->data[3] = file->data[0];
        file->data[4] = 0;
    }
    while (file->data[4] < wanted) {
        unsigned int next = fat_next(file->data[3]);
        if (next == 0) {
            if (!extend) return 0;
            next = fat_alloc_cluster();                         // Nowy klaster...
            if (next == 0 || !fat_set(file->data[3], (unsigned short)next)) return 0;   // ...dopięty na końcu łańcucha
        }
        file->data[3] = next;
        file->data[4]++;
    }
    return file->data[3];
}

static int fat16_read(File* file, void* buffer, unsigned int size) {
    unsigned char* destination = (unsigned char*)buffer;
    unsigned int count = 0;

    while (count < size && file->position < file->size) {
        unsigned int cluster = cluster_for_position(file, 0);
        if (cluster == 0) break;
        unsigned int in_cluster = file->position % cluster_bytes;
        if (!bcache_read(cluster_to_sector(cluster) + in_cluster / 512, sector_buffer)) break;

        unsigned char* box = (unsigned char*)sector_buffer;
        unsigned int offset = in_cluster % 512;
        while (offset < 512 && count < size && file->position < file->size) {
            destination[count++] = box[offset++];
            file->position++;
        }
    }
    return (int)count;
}

static int fat16_write(File* file, const void* buffer, unsigned int size) {
    const unsigned char* source = (const unsigned char*)buffer;
    unsigned int count = 0;

    while (count < size) {
        unsigned int cluster = cluster_for_position(file, 1);
        if (cluster == 0) break;                                // Dysk pełny
        unsigned int in_cluster = file->position % cluster_bytes;
        unsigned int sector = cluster_to_sector(cluster) + in_cluster / 512;
        unsigned int offset = in_cluster % 512;
        unsigned char* box = (unsigned char*)sector_buffer;

        // Jeśli zapisujemy tylko część sektora, resztę trzeba zachować: najpierw czytamy.
        // Cały sektor naraz (offset 0 i co najmniej 512 bajtów do zapisania) nadpisujemy bez czytania.
        if (offset != 0 || size - count < 512) {
            if (!bcache_read(sector, sector_buffer)) break;
        }
        while (offset < 512 && count < size) {
            box[offset++] = source[count++];
            file->position++;
        }
        if (!bcache_write(sector, sector_buffer)) break;
    }
    if (file->position > file->size) file->size = file->position;
    return (int)count;
}

static void fat16_close(File* file) {
    if (!(file->flags & O_WRITE)) return;

    // Plik był otwarty do zapisu: uaktualniamy w katalogu jego rozmiar i pierwszy klaster
    if (!bcache_read(file->data[1], dir_buffer)) return;
    FAT_DirEntry* entry = &((FAT_DirEntry*)dir_buffer)[file->data[2]];
    entry->file_size = file->size;
    entry->start_cluster = (unsigned short)file->data[0];
    bcache_write(file->data[1], dir_buffer);
}

static int fat16_readdir(FileSystem* fs, const char* path, int index, DirEntry* out) {
    (void)fs;
    unsigned int directory, sector;
    unsigned char name83[11];
    int is_root, entry_index;
    FAT_DirEntry entry;
    if (!fat_gotowy || !walk(path, &directory, name83, &is_root)) return 0;
    if (!is_root) {
        // Ścieżka wskazuje podkatalog: znajdujemy jego wpis i bierzemy numer klastra
        if (!dir_find(directory, name83, &sector, &entry_index, &entry)) return 0;
        if (!(entry.attributes & ATTR_DIRECTORY)) return 0;
        directory = entry.start_cluster;
    }

    int seen = 0;
    for (unsigned int n = 0; dir_sector(directory, n, &sector); n++) {
        if (!bcache_read(sector, dir_buffer)) return 0;
        FAT_DirEntry* entries = (FAT_DirEntry*)dir_buffer;
        for (int i = 0; i < 16; i++) {
            unsigned char first = entries[i].name[0];
            if (first == 0x00) return 0;                            // Koniec katalogu
            if (first == 0xE5 || first == '.') continue;            // Usunięty albo wpis "." / ".."
            if (entries[i].attributes & ATTR_VOLUME) continue;      // Etykieta dysku albo kawałek długiej nazwy
            if (seen++ != index) continue;
            fat_readable_name(&entries[i], out->name);
            out->size = entries[i].file_size;
            out->is_directory = (entries[i].attributes & ATTR_DIRECTORY) != 0;
            return 1;
        }
    }
    return 0;
}

static int fat16_unlink(FileSystem* fs, const char* path) {
    (void)fs;
    unsigned int directory, sector;
    unsigned char name83[11];
    int is_root, index;
    FAT_DirEntry entry;
    if (!fat_gotowy || !walk(path, &directory, name83, &is_root) || is_root) return 0;
    if (!dir_find(directory, name83, &sector, &index, &entry)) return 0;
    if (entry.attributes & ATTR_DIRECTORY) return 0;            // Katalogów tą funkcją nie usuwamy

    // Usunięcie pliku to dwa kroki: zwolnić jego klastry i oznaczyć wpis katalogu bajtem 0xE5.
    // Danych nikt nie zamazuje - stąd biorą się programy "odzyskujące skasowane pliki".
    fat_free_chain(entry.start_cluster);
    if (!bcache_read(sector, dir_buffer)) return 0;
    ((FAT_DirEntry*)dir_buffer)[index].name[0] = 0xE5;
    return bcache_write(sector, dir_buffer);
}

static int fat16_mkdir(FileSystem* fs, const char* path) {
    (void)fs;
    unsigned int parent, sector;
    unsigned char name83[11];
    int is_root, index;
    if (!fat_gotowy || !walk(path, &parent, name83, &is_root) || is_root) return 0;
    if (dir_find(parent, name83, &sector, &index, 0)) return 0;    // Już istnieje

    // Nowy katalog dostaje jeden wyzerowany klaster z dwoma obowiązkowymi wpisami:
    // "." (ja sam) i ".." (mój katalog nadrzędny; 0 = katalog główny).
    unsigned int cluster = fat_alloc_cluster();
    if (cluster == 0 || !zero_cluster(cluster)) return 0;
    static const unsigned char dot[11]    = { '.', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ' };
    static const unsigned char dotdot[11] = { '.', '.', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ' };
    for (int i = 0; i < 256; i++) dir_buffer[i] = 0;
    dir_write_entry(cluster_to_sector(cluster), 0, dot, ATTR_DIRECTORY, cluster, 0);
    dir_write_entry(cluster_to_sector(cluster), 1, dotdot, ATTR_DIRECTORY, parent, 0);

    // Na koniec wpis w katalogu nadrzędnym
    if (!dir_find_free(parent, &sector, &index)) { fat_free_chain(cluster); return 0; }
    return dir_write_entry(sector, index, name83, ATTR_DIRECTORY, cluster, 0);
}

static const FileSystemOps fat16_ops = {
    fat16_open, fat16_read, fat16_write, fat16_close, fat16_readdir, fat16_unlink, fat16_mkdir
};

FileSystem fat16_fs = { "fat16", &fat16_ops };
