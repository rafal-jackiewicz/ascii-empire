// --- PLIK: src/archive.c ---
// Archiwum Gracza. Wszystko tutaj to zwykły kod gry: o dysku, klastrach i sektorach
// nie ma ani słowa. Cała wiedza o plikach to sześć funkcji VFS.

#include "screen.h"
#include "text.h"
#include "kprintf.h"
#include "timer.h"
#include "sound.h"
#include "events.h"
#include "map.h"
#include "monitor.h"
#include "heap.h"
#include "vfs.h"
#include "savegame.h"
#include "game.h"
#include "archive.h"

#define MAX_SAVES 12

typedef struct {
    char file_name[VFS_NAME_MAX];   // Na przykład "GRA3.SAV"
    GameState state;                // Zawartość zapisu (żeby pokazać, gdzie stał Osadnik)
    int valid;                      // 1 = plik dał się wczytać i ma naszą pieczęć
} SaveSlot;

static SaveSlot slots[MAX_SAVES];
static int slot_count = 0;
static int selected = 0;
static int open = 0;

static void make_path(char* path, int size, const char* file_name) {
    ksnprintf(path, size, "%s/%s", SAVE_DIRECTORY, file_name);
}

void archive_init() {
    // Jeśli katalog już istnieje, vfs_mkdir po prostu zwróci 0 - nie szkodzi
    vfs_mkdir(SAVE_DIRECTORY);
}

// Czyta katalog zapisów i ładuje do pamięci krótki opis każdego pliku
static void refresh() {
    DirEntry entry;
    slot_count = 0;
    for (int index = 0; slot_count < MAX_SAVES && vfs_readdir(SAVE_DIRECTORY, index, &entry); index++) {
        if (entry.is_directory) continue;
        SaveSlot* slot = &slots[slot_count++];
        int i = 0;
        while (entry.name[i] != 0) { slot->file_name[i] = entry.name[i]; i++; }
        slot->file_name[i] = 0;

        char path[64];
        make_path(path, sizeof(path), entry.name);
        slot->valid = game_load(path, &slot->state);
    }
    if (selected >= slot_count) selected = slot_count > 0 ? slot_count - 1 : 0;
}

int archive_save_new() {
    // Szukamy pierwszej wolnej nazwy: GRA1.SAV, GRA2.SAV, ...
    char path[64];
    for (int number = 1; number <= 99; number++) {
        ksnprintf(path, sizeof(path), "%s/GRA%d.SAV", SAVE_DIRECTORY, number);
        int fd = vfs_open(path, O_READ);
        if (fd >= 0) {              // Taki plik już jest - próbujemy następny numer
            vfs_close(fd);
            continue;
        }
        if (!game_save(path, &state)) return 0;
        kprintf("[%u] Zapis gry: OK (Osadnik %d,%d) -> %s\n", global_ticks, state.osadnik_x, state.osadnik_y, path);
        game_message("Gra zapisana w pliku %s", path);
        return number;
    }
    return 0;
}

void archive_open() {
    refresh();
    open = 1;
    kprintf("[%u] Archiwum: %d zapisów w katalogu %s\n", global_ticks, slot_count, SAVE_DIRECTORY);
}

int archive_is_open() { return open; }

void archive_handle_event(int event) {
    if (event == EV_MENU_CANCEL) {
        open = 0;
        return;
    }
    if (slot_count == 0) return;

    if (event == EV_MOVE_UP && selected > 0) selected--;
    if (event == EV_MOVE_DOWN && selected < slot_count - 1) selected++;

    char path[64];
    make_path(path, sizeof(path), slots[selected].file_name);

    if (event == EV_MENU_ACCEPT) {
        int ok = game_load(path, &state);
        kprintf("[%u] Odczyt gry: %s (%s)\n", global_ticks, ok ? "OK" : "BŁĄD", path);
        if (ok) {
            camera_show(state.osadnik_x, state.osadnik_y);
            beep(1200, 10);
            open = 0;
        } else {
            beep(150, 10);
        }
    }
    if (event == EV_MENU_DELETE) {
        int ok = vfs_unlink(path);
        kprintf("[%u] Archiwum: usunięto %s: %s\n", global_ticks, path, ok ? "OK" : "BŁĄD");
        refresh();
    }
}

void archive_draw() {
    if (!open) return;
    int width = 560, height = 100 + MAX_SAVES * 20;
    int x = screen_width - width - 20, y = 150;         // Przy prawej krawędzi, żeby nie zasłaniać panelu wątków

    fill_rect(x - 3, y - 3, width + 6, height + 6, 255, 215, 0);       // Złota ramka
    fill_rect(x, y, width, height, 20, 20, 40);
    draw_text(x + 16, y + 12, "ARCHIWUM GRACZA", 255, 215, 0);
    draw_text(x + 16, y + 34, "strzałki: wybór   Enter: wczytaj   Backspace: usuń   Esc: wróć", 180, 180, 200);

    if (slot_count == 0) {
        draw_text(x + 16, y + 70, "Brak zapisów. Naciśnij Esc, a potem S, żeby zapisać grę.", 255, 255, 255);
        return;
    }
    for (int i = 0; i < slot_count; i++) {
        char line[80];
        if (slots[i].valid) {
            ksnprintf(line, sizeof(line), "%-12s Osadnik na polu (%d, %d)%s", slots[i].file_name,
                      slots[i].state.osadnik_x, slots[i].state.osadnik_y,
                      slots[i].state.miasto_aktywne ? ", miasto założone" : "");
        } else {
            ksnprintf(line, sizeof(line), "%-12s (to nie jest zapis gry)", slots[i].file_name);
        }
        int row_y = y + 66 + i * 20;
        if (i == selected) fill_rect(x + 8, row_y - 2, width - 16, 20, 70, 70, 130);    // Podświetlenie wyboru
        draw_text(x + 16, row_y, line, 255, 255, 255);
    }
}

// ---------------------------------------------------------------------
// SCENARIUSZ
// Plik tekstowy z liniami "klucz=wartość". Czytamy go w całości do pamięci i rozbieramy
// linia po linii. Nieznane klucze i błędne linie po prostu pomijamy - plik mógł edytować człowiek.
// ---------------------------------------------------------------------

// Czy napis 'text' (o długości 'length') jest równy słowu 'word'?
static int same(const char* text, int length, const char* word) {
    int i = 0;
    while (i < length && word[i] != 0 && text[i] == word[i]) i++;
    return i == length && word[i] == 0;
}

// Zamienia napis z cyfr na liczbę; zatrzymuje się na pierwszym znaku, który nie jest cyfrą
static int to_number(const char* text, int length) {
    int value = 0;
    for (int i = 0; i < length && text[i] >= '0' && text[i] <= '9'; i++) value = value * 10 + (text[i] - '0');
    return value;
}

int scenario_load(const char* path, Scenario* scenario) {
    // Wartości domyślne: obowiązują, gdy pliku nie ma albo czegoś w nim brakuje
    scenario->name[0] = 0;
    scenario->gold = 100;
    scenario->settler_x = CAPITAL_X - 2;
    scenario->settler_y = CAPITAL_Y;
    scenario->warriors = 0;
    scenario->seed = 0;

    unsigned int size = 0;
    char* text = (char*)vfs_load_file(path, &size);
    if (text == 0) return 0;

    unsigned int position = 0;
    while (position < size) {
        // Wyznaczamy jedną linię: od 'position' do znaku nowej linii (albo końca pliku)
        unsigned int end = position;
        while (end < size && text[end] != '\n') end++;
        unsigned int line_end = end;
        if (line_end > position && text[line_end - 1] == '\r') line_end--;      // Plik z Windows: \r\n

        // Szukamy znaku '=' dzielącego linię na klucz i wartość
        unsigned int equals = position;
        while (equals < line_end && text[equals] != '=') equals++;

        if (text[position] != '#' && equals < line_end) {
            const char* key = text + position;
            int key_length = (int)(equals - position);
            const char* value = text + equals + 1;
            int value_length = (int)(line_end - equals - 1);

            if (same(key, key_length, "zloto"))          scenario->gold = to_number(value, value_length);
            else if (same(key, key_length, "osadnik_x")) scenario->settler_x = to_number(value, value_length);
            else if (same(key, key_length, "osadnik_y")) scenario->settler_y = to_number(value, value_length);
            else if (same(key, key_length, "wojownicy")) scenario->warriors = to_number(value, value_length);
            else if (same(key, key_length, "ziarno"))    scenario->seed = to_number(value, value_length);
            else if (same(key, key_length, "nazwa")) {
                int i = 0;
                while (i < value_length && i < (int)sizeof(scenario->name) - 1) { scenario->name[i] = value[i]; i++; }
                scenario->name[i] = 0;
            }
        }
        position = end + 1;
    }
    free(text);
    return 1;
}
