// --- PLIK: src/logwin.c ---
// Okno "Dziennik" (rozkaz "dziennik"): historia dziennika jądra do przejrzenia w grze.
// Na prawdziwym komputerze to jedyny sposób, żeby po starcie wrócić do tego, co jądro
// wypisało, zanim gra przejęła ekran - portu szeregowego tam zwykle nie ma.
//
// Uwaga o współbieżności: historię czytamy bez blokady, a inne wątki mogą w tej samej chwili
// do niej dopisywać. Najgorsze, co się stanie, to jedna poszarpana linia przez jedną klatkę.

#include "console.h"
#include "wm.h"
#include "text.h"
#include "screen.h"
#include "kprintf.h"

#define LINE_HEIGHT 16
#define TOP_MARGIN  34              // Miejsce na przyciski

static Window* log_window = 0;
static unsigned int first_age = 0;  // Ile najnowszych linii pomijamy (0 = widać koniec dziennika)
static int page_lines = 20;

// CZYTANIE OD POCZĄTKU (rozdział 12.6)
// Na prawdziwym komputerze najciekawszy jest POCZĄTEK dziennika - a "wiek" linii liczony od końca
// zmienia się z każdą nową linią, więc strona uciekałaby spod aparatu. W tym trybie pamiętamy
// numer górnej linii liczony od najstarszej; widok stoi w miejscu, choćby dziennik rósł.
static int anchored = 0;
static unsigned int anchor_top = 0;

static unsigned int anchor_step() { return page_lines > 8 ? (unsigned int)page_lines - 6 : 2; }

static void click_older(Window* window, Widget* widget) {
    (void)window; (void)widget;
    if (anchored) { anchor_top = anchor_top > anchor_step() ? anchor_top - anchor_step() : 0; return; }
    unsigned int count = console_line_count();
    first_age += (unsigned int)page_lines - 2;                      // Dwie linie zostają dla orientacji
    if (first_age + 1 > count) first_age = count > 0 ? count - 1 : 0;
}

static void click_newer(Window* window, Widget* widget) {
    (void)window; (void)widget;
    if (anchored) { anchor_top += anchor_step(); return; }      // Koniec dziennika wykryje draw_log
    unsigned int step = (unsigned int)page_lines - 2;
    first_age = first_age > step ? first_age - step : 0;
}

static void click_end(Window* window, Widget* widget) {
    (void)window; (void)widget;
    anchored = 0;
    first_age = 0;
}

static void click_start(Window* window, Widget* widget) {
    (void)window; (void)widget;
    anchored = 1;
    anchor_top = 0;
}

// Ile bajtów napisu UTF-8 mieści się w 'limit' znakach? (Znak może mieć kilka bajtów.)
static int bytes_for_chars(const char* text, int limit) {
    const unsigned char* p = (const unsigned char*)text;
    for (int i = 0; i < limit && *p != 0; i++) utf8_decode(&p);
    return (int)(p - (const unsigned char*)text);
}

// Rysujemy OD DOŁU: najnowsza z widocznych linii leży na dole okna, starsze nad nią.
// Linię dłuższą niż okno łamiemy na kawałki - dziennik jądra miewa linie po 150 znaków.
static void draw_log(Window* window, int cx, int cy, int cw, int ch) {
    (void)window;
    int chars = (cw - 16) / 8;
    if (chars < 20) chars = 20;
    page_lines = (ch - TOP_MARGIN - 4) / LINE_HEIGHT;
    if (page_lines < 4) page_lines = 4;

    if (anchored) {
        // Dolna linia strony ma numer anchor_top + page_lines - 1 (od najstarszej); przeliczamy na wiek
        unsigned int count = console_line_count(), bottom = anchor_top + (unsigned int)page_lines - 1;
        if (bottom + 1 >= count) { anchored = 0; first_age = 0; }       // Doszliśmy do końca
        else first_age = count - 1 - bottom;
    }

    char line[256], piece[256];
    int y = cy + ch - 4 - LINE_HEIGHT;                              // Miejsce na najniższy wiersz
    for (unsigned int age = first_age; y >= cy + TOP_MARGIN; age++) {
        int length = console_get_line(age, line, sizeof(line));
        if (length < 0) break;

        // Najpierw liczymy, na ile kawałków linia się rozpadnie, potem rysujemy je od ostatniego
        int starts[16], pieces = 0, offset = 0;
        do {
            starts[pieces++] = offset;
            offset += bytes_for_chars(line + offset, chars);
        } while (line[offset] != 0 && pieces < 16);
        for (int i = pieces - 1; i >= 0 && y >= cy + TOP_MARGIN; i--) {
            int end = (i + 1 < pieces) ? starts[i + 1] : offset;
            int n = end - starts[i];
            for (int k = 0; k < n; k++) piece[k] = line[starts[i] + k];
            piece[n] = 0;
            draw_text(cx + 8, y, piece, i == 0 ? 225 : 170, i == 0 ? 225 : 170, i == 0 ? 225 : 170);
            y -= LINE_HEIGHT;
        }
    }

    if (anchored) ksnprintf(line, sizeof(line), "linii w pamięci: %u, strona od linii nr %u (od początku)", console_line_count(), anchor_top + 1);
    else ksnprintf(line, sizeof(line), "linii w pamięci: %u, pominiętych od końca: %u", console_line_count(), first_age);
    draw_text(cx + 434, cy + 10, line, 255, 215, 0);
}

// Przewijanie rozkazem: -1 = strona starszych linii, 1 = strona nowszych, 0 = początek dziennika
void logwin_page(int direction) {
    if (log_window == 0) return;
    if (!log_window->visible) { anchored = 0; first_age = 0; wm_show(log_window); }
    if (direction == 0) { click_start(log_window, 0); return; }
    if (direction < 0) click_older(log_window, 0); else click_newer(log_window, 0);
}

void logwin_show() {
    if (log_window == 0) return;
    anchored = 0;
    first_age = 0;
    wm_show(log_window);
}

void logwin_init() {
    int w = screen_width - 60, h = screen_height - 140;
    log_window = wm_create("Dziennik", 30, 40, w, h, draw_log);
    if (log_window == 0) return;
    wm_add_button(log_window, 8, 6, 96, "Starsze", click_older);
    wm_add_button(log_window, 112, 6, 96, "Nowsze", click_newer);
    wm_add_button(log_window, 216, 6, 96, "Koniec", click_end);
    wm_add_button(log_window, 320, 6, 104, "Początek", click_start);
    wm_hide(log_window);
}
