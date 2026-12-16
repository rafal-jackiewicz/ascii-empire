// --- PLIK: src/wm.c ---
// Menedżer okien. Cała sztuka sprowadza się do trzech pytań:
//   1. W jakiej kolejności rysować?   Od spodu do wierzchu - późniejsze zakrywa wcześniejsze.
//   2. Które okno dostaje kliknięcie? Pierwsze od WIERZCHU, które zawiera punkt kliknięcia.
//   3. Jak okno ma nie wyjść poza siebie? Okno przycinania zawężone do jego wnętrza.

#include "kprintf.h"
#include "timer.h"
#include "screen.h"
#include "text.h"
#include "mouse.h"
#include "map.h"
#include "tiles.h"
#include "wm.h"

static Window windows[WM_MAX_WINDOWS];

// STOS OKIEN: wskaźniki w kolejności od spodu (indeks 0) do wierzchu (indeks stack_count - 1).
// Kolejność na stosie JEST kolejnością nakładania - nie trzeba żadnych numerów warstw.
static Window* stack[WM_MAX_WINDOWS];
static int stack_count = 0;

// Przeciąganie: które okno i w którym miejscu paska tytułu "trzyma" je kursor
static Window* dragged = 0;
static int drag_offset_x, drag_offset_y;
static int previous_buttons = 0;

Window* wm_create(const char* title, int x, int y, int w, int h, void (*draw)(Window*, int, int, int, int)) {
    for (int i = 0; i < WM_MAX_WINDOWS; i++) {
        if (windows[i].used) continue;
        Window* window = &windows[i];
        window->used = 1;
        window->visible = 0;
        window->x = x; window->y = y; window->w = w; window->h = h;
        window->title = title;
        window->draw = draw;
        window->click = 0;
        window->data = 0;
        stack[stack_count++] = window;      // Nowe okno ląduje na wierzchu stosu (ale jest jeszcze ukryte)
        return window;
    }
    return 0;
}

void wm_raise(Window* window) {
    // Wyjmujemy okno ze stosu (zsuwając te nad nim o jedno miejsce w dół) i kładziemy na samej górze
    int position = -1;
    for (int i = 0; i < stack_count; i++) if (stack[i] == window) position = i;
    if (position < 0 || position == stack_count - 1) return;
    for (int i = position; i < stack_count - 1; i++) stack[i] = stack[i + 1];
    stack[stack_count - 1] = window;
}

void wm_show(Window* window) {
    if (window == 0) return;
    window->visible = 1;
    wm_raise(window);
}

void wm_hide(Window* window) {
    if (window == 0) return;
    window->visible = 0;
    if (dragged == window) dragged = 0;
}

void wm_toggle(Window* window) {
    if (window == 0) return;
    if (window->visible) wm_hide(window); else wm_show(window);
}

static int inside(const Window* window, int x, int y) {
    return x >= window->x && x < window->x + window->w && y >= window->y && y < window->y + window->h;
}

// Najwyższe widoczne okno zawierające punkt - szukamy od WIERZCHU stosu
static Window* top_window_at(int x, int y) {
    for (int i = stack_count - 1; i >= 0; i--) {
        if (stack[i]->visible && inside(stack[i], x, y)) return stack[i];
    }
    return 0;
}

int wm_window_at(int x, int y) { return top_window_at(x, y) != 0; }
int wm_dragging() { return dragged != 0; }

// Prostokąt przycisku "zamknij" w prawym rogu paska tytułu
static int on_close_box(const Window* window, int x, int y) {
    int bx = window->x + window->w - WM_BORDER - 18, by = window->y + WM_BORDER + 2;
    return x >= bx && x < bx + 16 && y >= by && y < by + 16;
}

// MYSZ. Interesują nas ZMIANY stanu lewego przycisku: chwila naciśnięcia i chwila puszczenia.
// Stan przycisków mysz podaje jako bity; zmianę wykrywamy, porównując z poprzednią klatką -
// dokładnie tak, jak w rozdziale 3.4 wykrywaliśmy naciśnięcie klawisza w raportach klawiatury USB.
void wm_update() {
    int buttons = mouse_buttons, x = mouse_x, y = mouse_y;
    int pressed = (buttons & 1) && !(previous_buttons & 1);
    int released = !(buttons & 1) && (previous_buttons & 1);
    previous_buttons = buttons;

    if (dragged != 0) {
        if (released || !(buttons & 1)) {
            kprintf("[%u] Okna: \"%s\" przesunięte do (%d, %d)\n", global_ticks, dragged->title, dragged->x, dragged->y);
            dragged = 0;
        } else {
            // Okno jedzie za kursorem. Pilnujemy, by pasek tytułu nie wyjechał poza ekran -
            // okna, którego nie da się złapać, nie dałoby się już przesunąć z powrotem.
            dragged->x = x - drag_offset_x;
            dragged->y = y - drag_offset_y;
            if (dragged->x < 40 - dragged->w) dragged->x = 40 - dragged->w;
            if (dragged->x > screen_width - 40) dragged->x = screen_width - 40;
            if (dragged->y < 0) dragged->y = 0;
            if (dragged->y > screen_height - WM_TITLE_HEIGHT) dragged->y = screen_height - WM_TITLE_HEIGHT;
        }
        return;
    }
    if (!pressed) return;

    Window* window = top_window_at(x, y);
    if (window == 0) return;                // Kliknięcie w mapę - nie nasza sprawa

    if (stack[stack_count - 1] != window) kprintf("[%u] Okna: \"%s\" na wierzch\n", global_ticks, window->title);
    wm_raise(window);                       // Kliknięte okno zawsze wychodzi na wierzch

    if (on_close_box(window, x, y)) {
        kprintf("[%u] Okna: \"%s\" zamknięte\n", global_ticks, window->title);
        wm_hide(window);
    } else if (y < window->y + WM_BORDER + WM_TITLE_HEIGHT) {
        dragged = window;                   // Chwyt za pasek tytułu: zaczynamy przeciąganie
        drag_offset_x = x - window->x;
        drag_offset_y = y - window->y;
    } else if (window->click != 0) {
        window->click(window, x - (window->x + WM_BORDER), y - (window->y + WM_BORDER + WM_TITLE_HEIGHT));
    }
}

static void draw_window(Window* window, int on_top) {
    int x = window->x, y = window->y, w = window->w, h = window->h;

    // Ramka i pasek tytułu. Okno na wierzchu ma złotą ramkę i jaśniejszy pasek - widać, które jest "czynne".
    if (on_top) fill_rect(x, y, w, h, 255, 215, 0); else fill_rect(x, y, w, h, 110, 110, 130);
    if (on_top) fill_rect(x + WM_BORDER, y + WM_BORDER, w - 2 * WM_BORDER, WM_TITLE_HEIGHT, 60, 60, 120);
    else        fill_rect(x + WM_BORDER, y + WM_BORDER, w - 2 * WM_BORDER, WM_TITLE_HEIGHT, 45, 45, 70);

    // Tytuł przycinamy do paska (bez miejsca na przycisk zamykania)
    screen_set_clip(x + WM_BORDER, y + WM_BORDER, w - 2 * WM_BORDER - 22, WM_TITLE_HEIGHT);
    draw_text(x + WM_BORDER + 8, y + WM_BORDER + 3, window->title, 255, 255, 255);
    screen_reset_clip();
    fill_rect(x + w - WM_BORDER - 18, y + WM_BORDER + 2, 16, 16, 170, 50, 50);
    draw_text(x + w - WM_BORDER - 14, y + WM_BORDER + 2, "x", 255, 255, 255);

    // Wnętrze: tło, a potem rysowanie właściciela - z oknem przycinania zawężonym do wnętrza
    int cx = x + WM_BORDER, cy = y + WM_BORDER + WM_TITLE_HEIGHT;
    int cw = w - 2 * WM_BORDER, ch = h - 2 * WM_BORDER - WM_TITLE_HEIGHT;
    fill_rect(cx, cy, cw, ch, 20, 20, 40);
    if (window->draw != 0) {
        screen_set_clip(cx, cy, cw, ch);
        window->draw(window, cx, cy, cw, ch);
        screen_reset_clip();
    }
}

// "Algorytm malarza": malujemy od najdalszego planu. Okno narysowane później zamalowuje
// fragmenty wcześniejszych - i to wystarcza, żeby okna poprawnie się zasłaniały.
void wm_draw() {
    int top = -1;
    for (int i = stack_count - 1; i >= 0 && top < 0; i--) if (stack[i]->visible) top = i;
    for (int i = 0; i < stack_count; i++) {
        if (stack[i]->visible) draw_window(stack[i], i == top);
    }
}

void wm_report() {
    kprintf("[%u] Okna (od wierzchu):", global_ticks);
    int shown = 0;
    for (int i = stack_count - 1; i >= 0; i--) {
        if (!stack[i]->visible) continue;
        kprintf(" \"%s\" w (%d, %d) %dx%d;", stack[i]->title, stack[i]->x, stack[i]->y, stack[i]->w, stack[i]->h);
        shown++;
    }
    kprintf(shown ? "\n" : " żadne nie jest otwarte\n");
}

// DWA OKNA POKAZOWE
static Window* demo_windows[2];

static void draw_diplomacy(Window* window, int cx, int cy, int cw, int ch) {
    (void)window; (void)cw; (void)ch;
    draw_text(cx + 12, cy + 10, "Poselstwo Barbarzyńców czeka przed bramą.", 255, 255, 255);
    draw_text(cx + 12, cy + 34, "\"Oddajcie złoto, a odejdziemy w pokoju.\"", 255, 215, 0);
    draw_text(cx + 12, cy + 66, "Ten napis jest celowo za długi i urywa się dokładnie na krawędzi okna, nie zalewając sąsiada.", 200, 200, 220);
    draw_text(cx + 12, cy + 98, "Chwyć pasek tytułu, żeby przesunąć okno.", 180, 180, 200);
}

static void draw_city(Window* window, int cx, int cy, int cw, int ch) {
    (void)window; (void)cw; (void)ch;
    if (tiles_active()) tiles_draw_sprite(SPRITE_CAPITAL, cx + 12, cy + 10, 0, 0, 0, 0);
    draw_text_font(font_big, cx + 40, cy + 2, "Stolica", 255, 215, 0);
    draw_text(cx + 12, cy + 44, "Mieszkańcy: 1200", 255, 255, 255);
    draw_text(cx + 12, cy + 64, "Mury: kamienne", 255, 255, 255);
    draw_text(cx + 12, cy + 84, "Kliknij okno pod spodem, by wyszło na wierzch.", 180, 180, 200);
}

void wm_demo_init() {
    demo_windows[0] = wm_create("Dyplomacja", 380, 120, 400, 170, draw_diplomacy);
    demo_windows[1] = wm_create("Miasto", 470, 200, 300, 150, draw_city);
}

void wm_demo_toggle(int which) {
    if (which < 0 || which > 1 || demo_windows[which] == 0) return;
    wm_toggle(demo_windows[which]);
    kprintf("[%u] Okna: \"%s\" %s\n", global_ticks, demo_windows[which]->title, demo_windows[which]->visible ? "otwarte" : "zamknięte");
}
