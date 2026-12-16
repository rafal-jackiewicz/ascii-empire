// --- PLIK: include/block.h ---
// Urządzenie blokowe i pamięć podręczna bloków.
// "Blok" to u nas jeden sektor dysku: 512 bajtów o kolejnym numerze (LBA).
#ifndef BLOCK_H_INCLUDED
#define BLOCK_H_INCLUDED

#define BLOCK_SIZE 512

// Urządzenie blokowe: cokolwiek, co umie przeczytać i zapisać sektor o podanym numerze.
// Znów tablica wskaźników na funkcje - system plików nie musi wiedzieć, czy pod spodem
// jest stary dysk ATA, czy (w rozdziale 12) kontroler AHCI.
typedef struct {
    const char* name;
    int (*read)(unsigned int lba, void* buffer);            // 1 = sukces
    int (*write)(unsigned int lba, const void* buffer);     // 1 = sukces
    int (*flush)();     // "Wszystko, co ci dałem, ma teraz trafić na talerz" (0 = urządzenie tego nie potrzebuje)
} BlockDevice;

extern BlockDevice ata_device;      // Stary Magazynier: dysk ATA, tryb PIO (plik ata.c)
extern BlockDevice ahci_device;     // Nowy Magazynier: dysk SATA, tryb DMA (plik ahci.c)
extern BlockDevice* disk;           // Dysk, z którego korzysta system plików (0 = brak)

// --- Pamięć Skryby: pamięć podręczna bloków (plik bcache.c) ---
void bcache_init();
int  bcache_read(unsigned int lba, void* buffer);           // Kopiuje sektor do 'buffer'; 1 = sukces
int  bcache_write(unsigned int lba, const void* buffer);    // Zapamiętuje nową treść sektora; 1 = sukces
void bcache_allow_writes(int allowed);                      // Pieczęć: 1 = dysk rozpoznany jako nasz, wolno zapisywać
int  bcache_writes_allowed();
void bcache_sync();                                         // Zapisuje na dysk wszystko, co czeka w pamięci
void bcache_set_enabled(int enabled);                       // 0 = każda operacja idzie wprost na dysk
int  bcache_is_enabled();

// Liczniki do pomiarów
typedef struct {
    unsigned int hits;              // Odczyty obsłużone z pamięci, bez dotykania dysku
    unsigned int misses;            // Odczyty, które musiały sięgnąć na dysk
    unsigned int writes;            // Prośby o zapis sektora
    unsigned int disk_reads;        // Ile sektorów naprawdę przeczytano z dysku
    unsigned int disk_writes;       // Ile sektorów naprawdę zapisano na dysk
} BlockStats;

void bcache_get_stats(BlockStats* stats);
void bcache_reset_stats();

void disk_race_start();                                     // Wyścig Magazynierów (plik disk_race.c)

#endif
