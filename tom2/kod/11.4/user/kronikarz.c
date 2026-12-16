// --- PLIK: user/kronikarz.c ---
// Kronikarz: program użytkownika, który pisze do pliku.
// Robi czterdzieści kroków, a każdą założoną osadę odnotowuje w pliku /dysk/KRONIKA.TXT.
// Na koniec otwiera plik ponownie, czyta go i liczy linie - także te z poprzednich uruchomień.

#include "ae.h"

int main(void) {
    int file = ae_open("/dysk/KRONIKA.TXT", O_WRITE | O_CREATE | O_APPEND);
    if (file < 0) {
        ae_printf("Kronikarz: nie mogę otworzyć kroniki - nie ma dysku albo ktoś inny właśnie w niej pisze.");
        return 1;
    }
    ae_fprintf(file, "--- Kronikarz zaczyna pracę (tyknięcie %u) ---\n", ae_ticks());

    int settlements = 0;
    for (int steps = 1; steps <= 40; ) {
        int direction = ae_random_below(4);
        if (!ae_can_enter(direction) || !ae_move(direction)) continue;
        if (steps % 8 == 0 && ae_build()) {
            int x, y;
            ae_where(&x, &y);
            settlements++;
            ae_fprintf(file, "Osada nr %d na polu (%d, %d)\n", settlements, x, y);
        }
        steps++;
    }
    ae_close(file);

    // Czytamy własną kronikę: liczymy znaki nowej linii
    file = ae_open("/dysk/KRONIKA.TXT", O_READ);
    char buffer[64];
    int lines = 0, bytes = 0, got;
    while ((got = ae_read(file, buffer, sizeof(buffer))) > 0) {
        for (int i = 0; i < got; i++) if (buffer[i] == '\n') lines++;
        bytes += got;
    }
    ae_close(file);
    ae_printf("Kronikarz: założyłem %d osad; kronika ma teraz %d linii (%d bajtów).", settlements, lines, bytes);
    return settlements;
}
