// --- PLIK: user/liga.c ---
// Wielki Turniej (klawisz F7): finał drugiego tomu.
// Sędzia nie zna zawodników z góry. Zagląda do katalogu /dysk/PROGRAMY, każdy plik .ELF
// uruchamia jako osobny program, czeka na wszystkich i zapisuje tabelę wyników do pliku.
// Żeby wystawić nowego zawodnika, wystarczy skopiować jego plik na dysk - jądra nie trzeba ruszać.

#include "ae.h"

#define MAX_PLAYERS 6
#define PROGRAMS_DIR "/dysk/PROGRAMY"
#define RESULTS_FILE "/dysk/WYNIKI.TXT"

typedef struct {
    char name[16];      // Nazwa pliku, np. "OSTROZNY.ELF"
    int pid;            // Numer programu (0 = nie udało się uruchomić)
    int score;          // Liczba osad (-1 = zabity albo nie wystartował)
} Player;

static Player players[MAX_PLAYERS];
static int player_count = 0;

// Czy nazwa kończy się na ".ELF"?
static int is_program(const char* name) {
    int length = ae_strlen(name);
    if (length < 5) return 0;
    const char* end = name + length - 4;
    return end[0] == '.' && end[1] == 'E' && end[2] == 'L' && end[3] == 'F';
}

int main(void) {
    // 1. Kto się zgłosił? Czytamy katalog pozycja po pozycji.
    DirEntry entry;
    for (int index = 0; ae_readdir(PROGRAMS_DIR, index, &entry) && player_count < MAX_PLAYERS; index++) {
        if (entry.is_directory || !is_program(entry.name)) continue;
        Player* player = &players[player_count++];
        ae_snprintf(player->name, sizeof(player->name), "%s", entry.name);
        ae_printf("Sędzia: zgłoszenie nr %d - %s (%u bajtów).", player_count, entry.name, entry.size);
    }
    if (player_count == 0) {
        ae_announce("Wielki Turniej odwołany: w katalogu /dysk/PROGRAMY nie ma zawodników.");
        return 1;
    }

    // 2. Start! Każdy zawodnik to osobny program z własną przestrzenią adresową.
    char text[100];
    ae_snprintf(text, sizeof(text), "Wielki Turniej! Zawodników z dysku: %d. Runda trwa 25 sekund.", player_count);
    ae_announce(text);
    for (int i = 0; i < player_count; i++) {
        char path[48];
        ae_snprintf(path, sizeof(path), "%s/%s", PROGRAMS_DIR, players[i].name);
        players[i].pid = ae_spawn(path);
    }

    // 3. Czekamy na wszystkich. Kto został zabity przez jądro, dostaje wynik -1.
    for (int i = 0; i < player_count; i++) {
        players[i].score = players[i].pid ? ae_wait(players[i].pid) : -1;
    }

    // 4. Tabela: sortowanie przez wstawianie, od najlepszego wyniku
    for (int i = 1; i < player_count; i++) {
        Player moved = players[i];
        int j = i;
        while (j > 0 && players[j - 1].score < moved.score) { players[j] = players[j - 1]; j--; }
        players[j] = moved;
    }

    // 5. Wyniki do pliku (dopisujemy - plik jest kroniką wszystkich turniejów) i do dziennika
    int file = ae_open(RESULTS_FILE, O_WRITE | O_CREATE | O_APPEND);
    if (file >= 0) ae_fprintf(file, "=== Wielki Turniej, tykniecie %u, zawodnikow: %d ===\n", ae_ticks(), player_count);
    for (int i = 0; i < player_count; i++) {
        if (players[i].score >= 0) ae_snprintf(text, sizeof(text), "%d. %s - %d osad", i + 1, players[i].name, players[i].score);
        else                       ae_snprintf(text, sizeof(text), "%d. %s - dyskwalifikacja", i + 1, players[i].name);
        ae_printf("Sędzia: %s", text);
        if (file >= 0) ae_fprintf(file, "%s\n", text);
    }
    if (file >= 0) ae_close(file);

    if (players[0].score >= 0) {
        ae_snprintf(text, sizeof(text), "Wielki Turniej: wygrywa %s (%d osad). Tabela w pliku %s.", players[0].name, players[0].score, RESULTS_FILE);
    } else {
        ae_snprintf(text, sizeof(text), "Wielki Turniej: nikt nie dotrwał do końca.");
    }
    ae_announce(text);
    return 0;
}
