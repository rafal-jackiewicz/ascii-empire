// --- PLIK: src/savegame.c ---
// Zapis i odczyt stanu gry. Porównaj z funkcjami save_game_fat16 i load_game_fat16 z tomu 1:
// tamte znały sektory, klastry i wpisy katalogu. Te znają cztery słowa: otwórz, pisz, czytaj, zamknij.

#include "vfs.h"
#include "savegame.h"

int game_save(const char* path, GameState* state) {
    int fd = vfs_open(path, O_WRITE | O_CREATE);
    if (fd < 0) return 0;
    int written = vfs_write(fd, state, sizeof(GameState));
    vfs_close(fd);
    return written == (int)sizeof(GameState);
}

int game_load(const char* path, GameState* state) {
    int fd = vfs_open(path, O_READ);
    if (fd < 0) return 0;

    // Czytamy do tymczasowej kopii: jeśli plik jest za krótki albo nie nasz, gra zostaje nietknięta
    GameState loaded;
    int got = vfs_read(fd, &loaded, sizeof(GameState));
    vfs_close(fd);

    if (got != (int)sizeof(GameState)) return 0;
    if (loaded.magic_number != 0x415343) return 0;      // To nie nasza gra!
    *state = loaded;
    return 1;
}
