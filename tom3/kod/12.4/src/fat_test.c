// --- PLIK: src/fat_test.c ---
// Test systemu plików (klawisz F2): zakładanie katalogów, pliki różnej długości,
// dopisywanie, obcinanie, usuwanie. Po teście dysk warto sprawdzić z Linuksa
// programem fsck.fat - nasz sterownik ma zostawić wolumin bez jednego błędu.

#include "kprintf.h"
#include "timer.h"
#include "heap.h"
#include "task.h"
#include "monitor.h"
#include "vfs.h"
#include "block.h"

static volatile int test_running = 0;

// Bajt nr 'i' pliku testowego o podanym "ziarnie": łatwo go odtworzyć przy sprawdzaniu
static unsigned char pattern(unsigned int seed, unsigned int i) {
    return (unsigned char)((i * 7 + seed * 13 + (i >> 8)) & 0xFF);
}

// Zapisuje plik o podanej długości porcjami po 'chunk' bajtów, a potem czyta go
// z powrotem (inną porcją) i porównuje bajt po bajcie. Zwraca 1, gdy wszystko się zgadza.
static int write_and_verify(const char* path, unsigned int length, unsigned int chunk, unsigned int seed) {
    static unsigned char buffer[3000];

    int fd = vfs_open(path, O_WRITE | O_CREATE | O_TRUNC);
    if (fd < 0) return 0;
    for (unsigned int done = 0; done < length; ) {
        unsigned int part = length - done < chunk ? length - done : chunk;
        for (unsigned int i = 0; i < part; i++) buffer[i] = pattern(seed, done + i);
        if (vfs_write(fd, buffer, part) != (int)part) { vfs_close(fd); return 0; }
        done += part;
    }
    vfs_close(fd);

    fd = vfs_open(path, O_READ);
    if (fd < 0 || vfs_size(fd) != (int)length) { if (fd >= 0) vfs_close(fd); return 0; }
    unsigned int checked = 0;
    int got;
    while ((got = vfs_read(fd, buffer, 1777)) > 0) {
        for (int i = 0; i < got; i++) {
            if (buffer[i] != pattern(seed, checked + i)) { vfs_close(fd); return 0; }
        }
        checked += got;
    }
    vfs_close(fd);
    return checked == length;
}

static void fat_test_thread(void* arg) {
    (void)arg;
    unsigned int start_tick = global_ticks;
    int errors = 0;
    bcache_reset_stats();
    kprintf("[%u] Test plików: start (pamięć podręczna bloków %s)\n", global_ticks, bcache_is_enabled() ? "włączona" : "WYŁĄCZONA");

    // 1. Katalogi: jeden w drugim
    //    (przy drugim uruchomieniu testu już istnieją - dlatego nie sprawdzamy wyniku,
    //    tylko upewniamy się, że PONOWNA próba założenia zostaje odrzucona)
    vfs_mkdir("/dysk/TEST");
    vfs_mkdir("/dysk/TEST/GLEBIEJ");
    if (vfs_mkdir("/dysk/TEST/GLEBIEJ")) errors++;

    // 2. Pliki o długościach dobranych złośliwie: wokół granicy sektora (512) i klastra
    static const unsigned int lengths[] = { 0, 1, 511, 512, 513, 2047, 2048, 2049, 4096, 10000, 100000 };
    char path[40];
    for (unsigned int i = 0; i < sizeof(lengths) / sizeof(lengths[0]); i++) {
        ksnprintf(path, sizeof(path), "/dysk/TEST/P%u.BIN", lengths[i]);
        int ok = write_and_verify(path, lengths[i], 700, i);
        kprintf("      %-26s %7u B  %s\n", path, lengths[i], ok ? "zgodny" : "BŁĄD!");
        if (!ok) errors++;
    }

    // 3. Duży plik w podkatalogu: 1 MB, czyli kilkaset klastrów w jednym łańcuchu
    int mega_ok = write_and_verify("/dysk/TEST/GLEBIEJ/MEGA.BIN", 1024 * 1024, 3000, 99);
    kprintf("      %-26s %7u B  %s\n", "/dysk/TEST/GLEBIEJ/MEGA.BIN", 1024 * 1024, mega_ok ? "zgodny" : "BŁĄD!");
    if (!mega_ok) errors++;

    // 4. Dopisywanie: trzy razy otwieramy ten sam plik i dopisujemy linię na końcu
    vfs_unlink("/dysk/TEST/DZIENNIK.TXT");
    int expected_size = 0;
    for (int i = 1; i <= 3; i++) {
        char line[40];
        int length = ksnprintf(line, sizeof(line), "Wpis numer %d\n", i);
        int fd = vfs_open("/dysk/TEST/DZIENNIK.TXT", O_WRITE | O_CREATE | O_APPEND);
        if (fd < 0 || vfs_write(fd, line, length) != length) errors++;
        if (fd >= 0) vfs_close(fd);
        expected_size += length;
    }
    int fd = vfs_open("/dysk/TEST/DZIENNIK.TXT", O_READ);
    if (fd < 0 || vfs_size(fd) != expected_size) errors++;
    if (fd >= 0) vfs_close(fd);

    // 5. Usuwanie: kasujemy trzy pliki; ich klastry muszą wrócić do puli
    if (!vfs_unlink("/dysk/TEST/P513.BIN")) errors++;
    if (!vfs_unlink("/dysk/TEST/P10000.BIN")) errors++;
    if (!vfs_unlink("/dysk/TEST/P100000.BIN")) errors++;
    if (vfs_open("/dysk/TEST/P513.BIN", O_READ) >= 0) errors++;       // Usuniętego pliku nie da się otworzyć

    // 6. Błędne prośby muszą być grzecznie odrzucone
    // Plik otwarty do zapisu jest zajęty: nie da się go otworzyć drugi raz ani usunąć
    int busy = vfs_open("/dysk/TEST/ZAJETY.TXT", O_WRITE | O_CREATE);
    if (busy < 0) errors++;
    if (vfs_open("/dysk/TEST/ZAJETY.TXT", O_READ) >= 0) errors++;
    if (vfs_unlink("/dysk/TEST/ZAJETY.TXT")) errors++;
    vfs_close(busy);
    if (!vfs_unlink("/dysk/TEST/ZAJETY.TXT")) errors++;       // Po zamknięciu - już można
    if (vfs_open("/dysk/NIE/MA/TAKIEGO.TXT", O_READ) >= 0) errors++;
    if (vfs_open("/dysk/TEST/zadluganazwapliku.txt", O_WRITE | O_CREATE) >= 0) errors++;
    if (vfs_mkdir("/dysk/TEST")) errors++;                            // Już istnieje
    if (vfs_open("/boot/NOWY.TXT", O_WRITE | O_CREATE) >= 0) errors++; // Moduły są tylko do odczytu

    vfs_list("/dysk/TEST");
    BlockStats stats;
    bcache_get_stats(&stats);
    kprintf("      system plików prosił o odczyt %u sektorów i zapis %u sektorów\n", stats.hits + stats.misses, stats.writes);
    kprintf("      dysk naprawdę wykonał:        %u odczytów i %u zapisów\n", stats.disk_reads, stats.disk_writes);
    kprintf("[%u] Test plików: %s (%u ms)\n", global_ticks, errors == 0 ? "ZALICZONY" : "BŁĄD!", (global_ticks - start_tick) * 10);
    game_message("Test plików: %s, błędów: %d", errors == 0 ? "zaliczony" : "NIEZALICZONY", errors);
    test_running = 0;
}

void fat_test_start() {
    if (test_running) return;
    test_running = 1;
    task_create("test plików", fat_test_thread, 0);
}
