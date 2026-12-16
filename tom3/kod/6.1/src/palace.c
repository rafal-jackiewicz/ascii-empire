// --- PLIK: src/palace.c ---
// Pałac w użyciu. Menedżer okien (wm.c) nie wie nic o grze; ten plik nie wie nic o rysowaniu ramek.
// Trzy okna i trzy lekcje:
//   "Wątki"      - stary panel staje się oknem: wystarczyło oddać mu funkcję rysującą,
//   "Pole"       - kliknięcie, którego nie przyjęło żadne okno, trafia do mapy,
//   "Zakończyć?" - okno z przyciskami zastępuje ręcznie rysowaną tabliczkę z rozdziału 1.4.

#include "kprintf.h"
#include "timer.h"
#include "screen.h"
#include "text.h"
#include "map.h"
#include "panel.h"
#include "monitor.h"
#include "process.h"
#include "block.h"
#include "acpi.h"
#include "vmm.h"
#include "wm.h"
#include "palace.h"

static Window* threads_window;
static Window* tile_window;
static Window* quit_window;

// --- Wątki ---
static void draw_threads(Window* window, int cx, int cy, int cw, int ch) {
    (void)cw; (void)ch;
    int height = draw_task_panel(cx, cy + 2);
    // Lista wątków rośnie i maleje - okno dopasowuje do niej swoją wysokość (od następnej klatki)
    window->h = height + WM_TITLE_HEIGHT + 2 * WM_BORDER + 4;
}

void palace_toggle_threads() { wm_toggle(threads_window); }

// --- Pole mapy ---
static int selected = 0, selected_tx, selected_ty;

static const char* terrain_name(int terrain) {
    static const char* names[6] = { "ocean", "piasek", "łąka", "las", "wzgórza", "góry" };
    return (terrain >= 0 && terrain < 6) ? names[terrain] : "nieznany";
}

static void draw_tile_info(Window* window, int cx, int cy, int cw, int ch) {
    (void)window; (void)cw; (void)ch;
    char line[64];
    ksnprintf(line, sizeof(line), "Pole (%d, %d)", selected_tx, selected_ty);
    draw_text(cx + 12, cy + 8, line, 255, 215, 0);

    // UWAGA: samo zajrzenie do nieodkrytego regionu by go odkryło (Mgła Wojny z tomu 2).
    // Kliknąć można tylko pole widoczne na ekranie, a więc już odkryte - ale sprawdzenie nic nie kosztuje.
    unsigned int region = (unsigned int)((selected_ty / REGION_TILES) * WORLD_REGIONS + selected_tx / REGION_TILES);
    if (!world_region_known(region)) { draw_text(cx + 12, cy + 30, "teren: nieodkryty", 255, 255, 255); return; }

    Tile* tile = tile_at(selected_tx, selected_ty);
    ksnprintf(line, sizeof(line), "teren: %s", terrain_name(tile->terrain));
    draw_text(cx + 12, cy + 30, line, 255, 255, 255);
    ksnprintf(line, sizeof(line), "można wejść: %s", is_walkable(selected_tx, selected_ty) ? "tak" : "nie");
    draw_text(cx + 12, cy + 48, line, 255, 255, 255);
    if (tile->building != 0) {
        int r, g, b;
        civilization_color(tile->owner, &r, &g, &b);
        ksnprintf(line, sizeof(line), "osada cywilizacji nr %d", tile->owner);
        draw_text(cx + 12, cy + 66, line, r, g, b);
    } else {
        draw_text(cx + 12, cy + 66, "zabudowa: brak", 200, 200, 220);
    }
    ksnprintf(line, sizeof(line), "region %u (strona pamięci pod %p)", region, WORLD_BASE + region * 4096);
    draw_text(cx + 12, cy + 84, line, 160, 160, 180);
}

void palace_update() {
    int x, y;
    if (!wm_take_outside_click(&x, &y)) return;
    // Kliknięcie poza oknami. Czy trafiło w mapę? Panel boczny i pasek stanu to też "tło", ale nie mapa.
    if (x >= panel_x() || y >= view_pixels_y) return;
    selected_tx = camera_x + x / TILE_SIZE;
    selected_ty = camera_y + y / TILE_SIZE;
    selected = 1;
    kprintf("[%u] Okna: kliknięto pole mapy (%d, %d)\n", global_ticks, selected_tx, selected_ty);

    // Okno stawiamy obok klikniętego pola, ale tak, żeby zmieściło się nad mapą
    tile_window->x = x + 24;
    tile_window->y = y + 8;
    if (tile_window->x + tile_window->w > panel_x()) tile_window->x = x - tile_window->w - 8;
    if (tile_window->y + tile_window->h > view_pixels_y) tile_window->y = view_pixels_y - tile_window->h;
    if (tile_window->x < 0) tile_window->x = 0;
    wm_show(tile_window);
}

// Żółta ramka wokół wskazanego pola - dopóki okno "Pole" jest otwarte i pole widać na ekranie
void palace_draw_selection() {
    if (!selected || !tile_window->visible) return;
    int col = selected_tx - camera_x, row = selected_ty - camera_y;
    if (col < 0 || col >= view_tiles_x || row < 0 || row >= view_tiles_y) return;
    int x = col * TILE_SIZE, y = row * TILE_SIZE;
    fill_rect(x, y, TILE_SIZE, 1, 255, 255, 0);
    fill_rect(x, y + TILE_SIZE - 1, TILE_SIZE, 1, 255, 255, 0);
    fill_rect(x, y, 1, TILE_SIZE, 255, 255, 0);
    fill_rect(x + TILE_SIZE - 1, y, 1, TILE_SIZE, 255, 255, 0);
}

// --- Zakończyć? ---
static void draw_quit(Window* window, int cx, int cy, int cw, int ch) {
    (void)window; (void)cw; (void)ch;
    draw_text(cx + 16, cy + 12, "Zakończyć grę i wyłączyć komputer?", 255, 255, 255);
    draw_text(cx + 16, cy + 74, "Enter: tak        Esc: nie", 160, 160, 180);
}

void palace_confirm_quit() {
    kprintf("[%u] Zakończ: zapisuję na dysk to, co czeka w pamięci, i wyłączam komputer\n", global_ticks);
    bcache_sync();              // Najpierw dane! Wyłączenie zasilania nie zaczeka na skrybę.
    acpi_shutdown();
    // Jeśli wróciliśmy, ACPI nie zadziałało. Zostaje uczciwy komunikat z dawnych lat.
    game_message("Teraz można bezpiecznie wyłączyć komputer.");
    wm_hide(quit_window);
}

static void quit_yes(Window* window, Widget* widget) { (void)window; (void)widget; palace_confirm_quit(); }
static void quit_no(Window* window, Widget* widget)  { (void)widget; wm_hide(window); }

void palace_ask_quit() {
    // Pytanie zawsze pojawia się na środku ekranu, nawet jeśli poprzednio je przesunięto
    quit_window->x = (screen_width - quit_window->w) / 2;
    quit_window->y = (screen_height - quit_window->h) / 2;
    wm_show(quit_window);
}

int palace_quit_open() { return quit_window->visible && wm_top() == quit_window; }

void palace_init() {
    threads_window = wm_create("Wątki", 8, 28, 332, 220, draw_threads);
    wm_show(threads_window);                // Lista wątków jest widoczna od startu, jak dotąd

    tile_window = wm_create("Pole", 100, 100, 300, 136, draw_tile_info);

    quit_window = wm_create("Zakończyć?", 300, 300, 330, 126, draw_quit);
    wm_add_button(quit_window, 16, 40, 140, "Tak, wyłącz", quit_yes);
    wm_add_button(quit_window, 168, 40, 140, "Nie, gram dalej", quit_no);
}
