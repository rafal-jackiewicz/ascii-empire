// --- PLIK: src/scores.c ---
// Gra korzysta z sieci WWW: pobiera tablicę wyników, zgłasza własny wynik i ściąga nowe scenariusze.
// Każda z trzech czynności to jedno wywołanie http_get w osobnym wątku.

#include "scores.h"
#include "http.h"
#include "lobby.h"
#include "text.h"
#include "wm.h"
#include "vfs.h"
#include "sysnum.h"
#include "game.h"
#include "rtc.h"
#include "sync.h"
#include "task.h"
#include "timer.h"
#include "monitor.h"
#include "kprintf.h"

#define ROWS 8
#define TEXT_MAX 4096               // Tablica wyników i scenariusz to małe pliki tekstowe

static char server[80] = "http://10.0.2.2:8000";
typedef struct { char name[32]; int points; } Row;
static Row rows[ROWS];
static int row_count = 0;
static char status_line[80] = "Rozkaz: wyniki";
static Spinlock scores_lock = SPINLOCK_INIT;
static Window* scores_window = 0;
static volatile int busy = 0;
static volatile int show_requested = 0;

// Odbiorca zawartości: zbiera ją w pamięci, pilnując rozmiaru
typedef struct { char text[TEXT_MAX]; int length; } TextBuffer;
static TextBuffer download;

static int collect(const unsigned char* data, int length, void* context) {
    TextBuffer* buffer = (TextBuffer*)context;
    if (buffer->length + length >= TEXT_MAX) return 0;      // Za duże jak na to, czego się spodziewamy: przerywamy
    for (int i = 0; i < length; i++) buffer->text[buffer->length + i] = (char)data[i];
    buffer->length += length;
    buffer->text[buffer->length] = 0;
    return 1;
}

// Cały pobrany tekst musi być poprawnym UTF-8; z bajtów sterujących dopuszczamy tylko końce linii.
// Sprawdzamy wszystkie pobrane bajty, nie "do pierwszego zera": zero w środku też znaczy, że to nie jest tekst.
static int text_is_clean(const char* text, int length) {
    const unsigned char* p = (const unsigned char*)text;
    const unsigned char* end = p + length;
    while (p < end) {
        if (*p == 0) return 0;
        unsigned int code = utf8_decode(&p);
        if (code == 0xFFFD || code == 127 || (code < 32 && code != '\n' && code != '\r' && code != '\t')) return 0;
    }
    return 1;
}

static void set_status(const char* text) {
    spin_lock(&scores_lock);
    int i = 0;
    for (; i < (int)sizeof(status_line) - 1 && text[i] != 0; i++) status_line[i] = text[i];
    status_line[i] = 0;
    spin_unlock(&scores_lock);
}

// --- Tablica wyników: plik tekstowy, w każdej linii "Imię;punkty" ---
static void fetch_thread(void* arg) {
    (void)arg;
    char url[128];
    HttpResult result;
    ksnprintf(url, sizeof(url), "%s/wyniki.txt", server);
    download.length = 0; download.text[0] = 0;
    if (!http_get(url, collect, &download, &result) || !text_is_clean(download.text, download.length)) {
        kprintf("[%u] Wyniki: nie udało się pobrać %s: %s (kod %d)\n", global_ticks, url, result.error ? result.error : "zawartość nie jest czystym tekstem", result.status);
        set_status("Nie udało się pobrać tablicy wyników");
        busy = 0;
        return;
    }
    // Rozbiór linii. Wszystko, co nie pasuje do wzoru "tekst;liczba", po prostu pomijamy.
    spin_lock(&scores_lock);
    row_count = 0;
    const char* p = download.text;
    while (*p != 0 && row_count < ROWS) {
        int n = 0;
        while (*p != 0 && *p != '\n' && *p != ';' && n < (int)sizeof(rows[0].name) - 1) rows[row_count].name[n++] = *p++;
        if (((unsigned char)*p & 0xC0) == 0x80) {           // Obcięliśmy w środku znaku: cofamy się do jego początku
            while (n > 0 && ((unsigned char)rows[row_count].name[n - 1] & 0xC0) == 0x80) n--;
            if (n > 0) n--;
        }
        while (*p != 0 && *p != '\n' && *p != ';') p++;     // Reszta za długiego imienia
        rows[row_count].name[n] = 0;
        int points = 0, digits = 0;
        if (*p == ';') {
            for (p++; *p >= '0' && *p <= '9' && points < 100000000; p++, digits++) points = points * 10 + (*p - '0');
        }
        if (n > 0 && digits > 0) { rows[row_count].points = points; row_count++; }
        while (*p != 0 && *p != '\n') p++;
        if (*p == '\n') p++;
    }
    int count = row_count;
    spin_unlock(&scores_lock);
    kprintf("[%u] Wyniki: pobrano %u bajtów z %s, pozycji na tablicy: %d\n", global_ticks, result.body_bytes, url, count);
    for (int i = 0; i < count; i++) kprintf("      %d. %s - %d\n", i + 1, rows[i].name, rows[i].points);
    set_status("Tablica pobrana z serwera");
    show_requested = 1;                 // Okno pokaże pętla gry: stos okien należy do niej i nie ma własnej blokady
    busy = 0;
}

// --- Zgłoszenie wyniku: dane w adresie, po znaku zapytania ---
// W adresie URL wolno używać tylko części znaków ASCII. Wszystko inne - spację, polskie litery -
// zapisuje się jako %XX, bajt po bajcie (dla UTF-8: każdy bajt znaku osobno).
static int url_encode(const char* text, char* out, int size) {
    static const char hex[] = "0123456789ABCDEF";
    int n = 0;
    for (; *text != 0 && n < size - 4; text++) {
        unsigned char c = (unsigned char)*text;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.') out[n++] = (char)c;
        else { out[n++] = '%'; out[n++] = hex[c >> 4]; out[n++] = hex[c & 15]; }
    }
    out[n] = 0;
    return n;
}

static void submit_thread(void* arg) {
    (void)arg;
    char url[200], name[80];
    HttpResult result;
    url_encode(lobby_my_name(), name, sizeof(name));
    int points = gold + (int)game_turn() * 10;
    ksnprintf(url, sizeof(url), "%s/zglos?imie=%s&punkty=%d", server, name, points);
    download.length = 0; download.text[0] = 0;
    int ok = http_get(url, collect, &download, &result) && text_is_clean(download.text, download.length);
    for (int i = 0; i < download.length; i++) if (download.text[i] == '\n' || download.text[i] == '\r') download.text[i] = ' ';
    if (ok) kprintf("[%u] Wyniki: zgłoszono %d punktów jako \"%s\"; serwer odpowiedział: %s\n", global_ticks, points, lobby_my_name(), download.text);
    else kprintf("[%u] Wyniki: zgłoszenie nieudane: %s (kod %d)\n", global_ticks, result.error ? result.error : "?", result.status);
    set_status(ok ? "Wynik zgłoszony" : "Zgłoszenie nieudane");
    busy = 0;
}

// --- Scenariusz: mały plik tekstowy, który gra wczyta przy następnym starcie ---
static char scenario_name[24];

static void scenario_thread(void* arg) {
    (void)arg;
    char url[160];
    HttpResult result;
    ksnprintf(url, sizeof(url), "%s/scenariusze/%s.txt", server, scenario_name);
    download.length = 0; download.text[0] = 0;
    int ok = http_get(url, collect, &download, &result);
    // Zanim cokolwiek trafi na dysk: plik musi być kompletny (o to dba http_get), być czystym tekstem
    // i wyglądać jak scenariusz. Dopiero wtedy zastępujemy nim dotychczasowy - nigdy połową nowego.
    int looks_right = 0;
    for (int i = 0; ok && i + 6 <= download.length; i++) {
        if ((i == 0 || download.text[i - 1] == '\n') && download.text[i] == 'n' && download.text[i + 1] == 'a' && download.text[i + 2] == 'z' &&
            download.text[i + 3] == 'w' && download.text[i + 4] == 'a' && download.text[i + 5] == '=') looks_right = 1;
    }
    if (!ok || !text_is_clean(download.text, download.length) || !looks_right) {
        kprintf("[%u] Scenariusz: \"%s\" odrzucony: %s (kod %d); plik na dysku bez zmian\n", global_ticks, scenario_name,
                !ok ? (result.error ? result.error : "?") : "to nie wygląda na scenariusz", result.status);
        set_status("Scenariusz odrzucony");
        busy = 0;
        return;
    }
    int file = vfs_open("/dysk/SCENARIO.TXT", O_WRITE | O_CREATE | O_TRUNC);
    int written = file >= 0 ? vfs_write(file, download.text, (unsigned int)download.length) : -1;
    if (file >= 0) vfs_close(file);
    if (written == download.length) {
        kprintf("[%u] Scenariusz: \"%s\" (%d bajtów) zapisany jako /dysk/SCENARIO.TXT - zacznie obowiązywać po ponownym uruchomieniu gry\n", global_ticks, scenario_name, written);
        game_message("Nowy scenariusz pobrany: %s", scenario_name);
        set_status("Scenariusz zapisany na dysku");
    } else {
        kprintf("[%u] Scenariusz: nie udało się zapisać pliku (czy jest dysk?)\n", global_ticks);
        set_status("Brak dysku na scenariusz");
    }
    busy = 0;
}

static void start(void (*thread)(void*), const char* name) {
    if (busy) { kprintf("[%u] Wyniki: poprzednia rozmowa z serwerem jeszcze trwa\n", global_ticks); return; }
    busy = 1;
    task_create(name, thread, 0);
}

void scores_fetch(void)  { start(fetch_thread, "wyniki"); }
void scores_submit(void) { start(submit_thread, "zgłoszenie"); }

int scores_scenario(const char* name) {
    // Nazwa trafia do adresu, więc dopuszczamy tylko litery, cyfry, myślnik i podkreślenie -
    // żadnych ukośników ani kropek, którymi dałoby się wskazać inny plik na serwerze.
    int n = 0;
    for (; name[n] != 0 && n < (int)sizeof(scenario_name) - 1; n++) {
        char c = name[n];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_')) { n = 0; break; }
        scenario_name[n] = c;
    }
    scenario_name[n] = 0;
    if (n == 0) { kprintf("[%u] Scenariusz: nazwa może zawierać tylko litery, cyfry, - i _\n", global_ticks); return 0; }
    // Za długiej nazwy nie obcinamy po cichu: pobralibyśmy inny plik, niż wpisano
    if (name[n] != 0) { scenario_name[0] = 0; kprintf("[%u] Scenariusz: nazwa jest za długa (najwyżej %d znaki)\n", global_ticks, (int)sizeof(scenario_name) - 1); return 0; }
    start(scenario_thread, "scenariusz");
    return 1;
}

const char* scores_server(void) { return server; }

void scores_set_server(const char* url) {
    int n = 0;
    for (; url[n] != 0 && url[n] != ' ' && n < (int)sizeof(server) - 1; n++) server[n] = url[n];
    while (n > 0 && server[n - 1] == '/') n--;
    server[n] = 0;
    kprintf("[%u] Wyniki: serwer gry to teraz %s\n", global_ticks, server);
}

static void draw_scores(Window* window, int cx, int cy, int cw, int ch) {
    (void)window; (void)cw; (void)ch;
    char line[80];
    // Rysujemy z kopii zrobionej pod blokadą: wątek "wyniki" może w tej samej chwili przepisywać tablicę
    static Row copy[ROWS];
    spin_lock(&scores_lock);
    int count = row_count;
    for (int i = 0; i < count; i++) {
        for (int k = 0; k < (int)sizeof(copy[i].name); k++) copy[i].name[k] = rows[i].name[k];
        copy[i].points = rows[i].points;
    }
    ksnprintf(line, sizeof(line), "%s", status_line);
    spin_unlock(&scores_lock);
    draw_text(cx + 12, cy + 8, line, 255, 215, 0);
    for (int i = 0; i < count; i++) {
        ksnprintf(line, sizeof(line), "%d. %s", i + 1, copy[i].name);
        draw_text(cx + 12, cy + 32 + i * 18, line, 255, 255, 255);
        ksnprintf(line, sizeof(line), "%d", copy[i].points);
        draw_text(cx + 300, cy + 32 + i * 18, line, 255, 215, 0);
    }
}

// Wołane z pętli gry raz na klatkę. Wątek pobierający tablicę nie dotyka okien sam - zostawia prośbę.
void scores_poll(void) {
    if (show_requested) {
        show_requested = 0;
        if (scores_window != 0) wm_show(scores_window);
    }
}

void scores_init(void) {
    scores_window = wm_create("Tablica wyników", 200, 120, 400, 210, draw_scores);
    wm_hide(scores_window);
}
