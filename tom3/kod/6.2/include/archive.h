// --- PLIK: include/archive.h ---
// Archiwum Gracza: wiele zapisów gry, ekran wyboru i scenariusz wczytywany z pliku
#ifndef ARCHIVE_H_INCLUDED
#define ARCHIVE_H_INCLUDED

#define SAVE_DIRECTORY "/dysk/ZAPISY"

void archive_init();                    // Zakłada katalog zapisów, jeśli go nie ma
int  archive_save_new();                // Zapisuje grę do nowego pliku GRAn.SAV; zwraca n albo 0

// Ekran wyboru zapisu
void archive_open();                    // Czyta listę zapisów i pokazuje ekran
int  archive_is_open();
void archive_handle_event(int event);   // Strzałki, Enter, Backspace, Esc - gdy ekran jest otwarty
void archive_draw();

// Scenariusz: ustawienia początkowe gry z pliku tekstowego /dysk/SCENARIO.TXT
typedef struct {
    char name[40];                      // Nazwa scenariusza (pokazywana na starcie)
    int gold;                           // Złoto na początek
    int settler_x, settler_y;           // Gdzie startuje Osadnik
    int warriors;                       // Ilu wojowników ma gracz na starcie
    int seed;                           // Ziarno generatora świata: inna liczba = inna mapa
} Scenario;

int scenario_load(const char* path, Scenario* scenario);    // 1 = plik wczytany (braki uzupełnione domyślnymi)

#endif
