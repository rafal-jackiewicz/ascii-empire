// --- PLIK: src/wm.c ---
// Menedżer okien. Cała sztuka sprowadza się do trzech pytań:
//   1. W jakiej kolejności rysować?   Od spodu do wierzchu - późniejsze zakrywa wcześniejsze.
//   2. Które okno dostaje kliknięcie? Pierwsze od WIERZCHU, które zawiera punkt kliknięcia.
//   3. Jak okno ma nie wyjść poza siebie? Okno przycinania zawężone do jego wnętrza.

#include "orders.h"
#include "kprintf.h"
#include "timer.h"
#include "screen.h"
#include "text.h"
#include "mouse.h"
#include "map.h"
#include "tiles.h"
#include "keyboard.h"
#include "events.h"
#include "game.h"
#include "monitor.h"
#include "audio.h"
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

// Przycisk, na którym wciśnięto lewy klawisz myszy. Zadziała dopiero przy PUSZCZENIU - i tylko wtedy,
// gdy kursor nadal jest nad nim. Tak zachowują się przyciski we wszystkich systemach: daje to
// użytkownikowi szansę rozmyślić się (zjechać kursorem i puścić obok).
static Window* pressed_window = 0;
static int pressed_widget = -1;

// Kliknięcie, którego nie chciało żadne okno
static int outside_click = 0, outside_x, outside_y;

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
        window->widget_count = 0;
        window->focus = -1;
        stack[stack_count++] = window;      // Nowe okno ląduje na wierzchu stosu (ale jest jeszcze ukryte)
        return window;
    }
    // Brak miejsca nie może przejść po cichu: okno, którego nie ma, nie pokaże się nigdy, a nikt nie będzie wiedział dlaczego
    kprintf("Okna: BRAK MIEJSCA na okno \"%s\" (limit %d) - zwiększ WM_MAX_WINDOWS\n", title, WM_MAX_WINDOWS);
    return 0;
}

// KONTROLKI
static Widget* add_widget(Window* window, int kind, int x, int y, int w, int h, const char* text) {
    if (window == 0 || window->widget_count >= WM_MAX_WIDGETS) return 0;
    Widget* widget = &window->widgets[window->widget_count++];
    widget->kind = kind;
    widget->x = x; widget->y = y; widget->w = w; widget->h = h;
    widget->text = text;
    widget->buffer = 0;
    widget->capacity = 0;
    widget->action = 0;
    return widget;
}

Widget* wm_add_label(Window* window, int x, int y, const char* text) {
    return add_widget(window, WIDGET_LABEL, x, y, text_width(font_normal, text), 16, text);
}

Widget* wm_add_button(Window* window, int x, int y, int w, const char* text, void (*action)(Window*, Widget*)) {
    Widget* widget = add_widget(window, WIDGET_BUTTON, x, y, w, 24, text);
    if (widget != 0) widget->action = action;
    return widget;
}

Widget* wm_add_text(Window* window, int x, int y, int w, char* buffer, int capacity, void (*action)(Window*, Widget*)) {
    Widget* widget = add_widget(window, WIDGET_TEXT, x, y, w, 24, "");
    if (widget != 0) { widget->buffer = buffer; widget->capacity = capacity; widget->action = action; buffer[0] = 0; }
    return widget;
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
    window->focus = -1;                     // Ukryte okno nie może trzymać klawiatury
    if (dragged == window) dragged = 0;
    if (pressed_window == window) pressed_window = 0;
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

// Która kontrolka okna leży pod punktem ekranu? Zwraca jej numer albo -1.
static int widget_at(const Window* window, int x, int y) {
    int local_x = x - (window->x + WM_BORDER), local_y = y - (window->y + WM_BORDER + WM_TITLE_HEIGHT);
    for (int i = 0; i < window->widget_count; i++) {
        const Widget* widget = &window->widgets[i];
        if (widget->kind == WIDGET_LABEL) continue;         // Etykiety nie reagują na mysz
        if (local_x >= widget->x && local_x < widget->x + widget->w && local_y >= widget->y && local_y < widget->y + widget->h) return i;
    }
    return -1;
}

int wm_text_focus();
// Sterownik klawiatury musi wiedzieć, czy klawisze mają być znakami - mówimy mu to po każdej zmianie fokusu
static void update_text_mode() { keyboard_text_mode = wm_text_focus(); }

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
    // Puszczenie klawisza myszy nad przyciskiem, na którym go wciśnięto: przycisk działa
    if (released && pressed_window != 0) {
        Window* window = pressed_window;
        int index = pressed_widget;
        pressed_window = 0;
        if (window->visible && top_window_at(x, y) == window && widget_at(window, x, y) == index) {
            Widget* widget = &window->widgets[index];
            kprintf("[%u] Okna: \"%s\": przycisk \"%s\"\n", global_ticks, window->title, widget->text);
            if (widget->action != 0) widget->action(window, widget);
        }
        return;
    }
    if (!pressed) { update_text_mode(); return; }

    Window* window = top_window_at(x, y);
    if (window == 0) {                      // Kliknięcie poza oknami: pola tekstowe tracą fokus...
        for (int i = 0; i < stack_count; i++) stack[i]->focus = -1;
        update_text_mode();
        outside_click = 1;                  // ...a kliknięcie zostawiamy do odebrania temu, kto rysuje tło (mapie)
        outside_x = x;
        outside_y = y;
        return;
    }

    if (stack[stack_count - 1] != window) kprintf("[%u] Okna: \"%s\" na wierzch\n", global_ticks, window->title);
    wm_raise(window);                       // Kliknięte okno zawsze wychodzi na wierzch

    if (on_close_box(window, x, y)) {
        kprintf("[%u] Okna: \"%s\" zamknięte\n", global_ticks, window->title);
        wm_hide(window);
    } else if (y < window->y + WM_BORDER + WM_TITLE_HEIGHT) {
        dragged = window;                   // Chwyt za pasek tytułu: zaczynamy przeciąganie
        drag_offset_x = x - window->x;
        drag_offset_y = y - window->y;
    } else {
        // Kliknięcie we wnętrzu: najpierw pytamy kontrolki, potem (jeśli żadna nie chce) właściciela okna
        int index = widget_at(window, x, y);
        window->focus = -1;
        if (index >= 0 && window->widgets[index].kind == WIDGET_BUTTON) {
            pressed_window = window;
            pressed_widget = index;
        } else if (index >= 0 && window->widgets[index].kind == WIDGET_TEXT) {
            window->focus = index;          // Pole tekstowe dostaje fokus: odtąd klawisze trafiają do niego
        } else if (window->click != 0) {
            window->click(window, x - (window->x + WM_BORDER), y - (window->y + WM_BORDER + WM_TITLE_HEIGHT));
        }
    }
    update_text_mode();
}

// KLAWIATURA
// Fokus ma najwyżej jedno pole: to wskazane w oknie leżącym na wierzchu.
static Widget* focused_widget() {
    for (int i = stack_count - 1; i >= 0; i--) {
        if (!stack[i]->visible) continue;
        Window* top = stack[i];             // Pierwsze widoczne od góry = okno na wierzchu
        if (top->focus >= 0 && top->focus < top->widget_count) return &top->widgets[top->focus];
        return 0;
    }
    return 0;
}

static Window* top_visible() {
    for (int i = stack_count - 1; i >= 0; i--) if (stack[i]->visible) return stack[i];
    return 0;
}

int wm_text_focus() { return focused_widget() != 0; }

// KIEROWANIE ZDARZEŃ: kliknięcie dostaje okno na wierzchu pod kursorem. Jeśli żadnego tam nie ma,
// kliknięcie "przelatuje" do tła. Ta funkcja oddaje je (raz) temu, kto o nie zapyta.
int wm_take_outside_click(int* x, int* y) {
    if (!outside_click) return 0;
    outside_click = 0;
    *x = outside_x;
    *y = outside_y;
    return 1;
}

// Klawisz Esc: zamyka okno leżące na wierzchu. Zwraca 1, jeśli było co zamykać.
int wm_close_top() {
    Window* window = top_visible();
    if (window == 0) return 0;
    kprintf("[%u] Okna: \"%s\" zamknięte klawiszem Esc\n", global_ticks, window->title);
    wm_hide(window);
    update_text_mode();
    return 1;
}

Window* wm_top() { return top_visible(); }

void wm_char(unsigned int code) {
    Widget* widget = focused_widget();
    if (widget == 0 || code < 32) return;
    char bytes[4];
    int count = utf8_encode(code, bytes), length = 0;
    while (widget->buffer[length] != 0) length++;
    if (length + count >= widget->capacity) return;         // Nie mieści się (zostawiamy miejsce na zero kończące)
    for (int i = 0; i < count; i++) widget->buffer[length + i] = bytes[i];
    widget->buffer[length + count] = 0;
}

void wm_key_backspace() {
    Widget* widget = focused_widget();
    if (widget == 0) return;
    int length = 0;
    while (widget->buffer[length] != 0) length++;
    if (length == 0) return;
    // Usuwamy ostatni ZNAK, nie ostatni bajt: cofamy się przez bajty "ciągu dalszego" (10xxxxxx)
    // aż do bajtu, który zaczyna znak. Inaczej z litery "ż" zostałaby połowa.
    length--;
    while (length > 0 && ((unsigned char)widget->buffer[length] & 0xC0) == 0x80) length--;
    widget->buffer[length] = 0;
}

void wm_key_enter() {
    Widget* widget = focused_widget();
    Window* window = top_visible();
    if (widget != 0 && widget->action != 0) widget->action(window, widget);
}

void wm_key_escape() {
    Window* window = top_visible();
    if (window != 0) window->focus = -1;
    update_text_mode();
}

static void draw_widget(Window* window, int index, int cx, int cy, int on_top) {
    Widget* widget = &window->widgets[index];
    int x = cx + widget->x, y = cy + widget->y;
    int hover = on_top && mouse_x >= x && mouse_x < x + widget->w && mouse_y >= y && mouse_y < y + widget->h;

    if (widget->kind == WIDGET_LABEL) {
        draw_text(x, y, widget->text, 255, 255, 255);
    } else if (widget->kind == WIDGET_BUTTON) {
        // Trzy wyglądy: zwykły, podświetlony (kursor nad nim) i wciśnięty (klawisz myszy trzymany)
        int down = pressed_window == window && pressed_widget == index && hover;
        fill_rect(x, y, widget->w, widget->h, 255, 215, 0);
        if (down)       fill_rect(x + 1, y + 1, widget->w - 2, widget->h - 2, 30, 30, 60);
        else if (hover) fill_rect(x + 1, y + 1, widget->w - 2, widget->h - 2, 90, 90, 160);
        else            fill_rect(x + 1, y + 1, widget->w - 2, widget->h - 2, 60, 60, 110);
        draw_text(x + (widget->w - text_width(font_normal, widget->text)) / 2 + (down ? 1 : 0), y + 4 + (down ? 1 : 0), widget->text, 255, 255, 255);
    } else if (widget->kind == WIDGET_TEXT) {
        int focused = on_top && window->focus == index;
        if (focused) fill_rect(x, y, widget->w, widget->h, 255, 215, 0); else fill_rect(x, y, widget->w, widget->h, 120, 120, 140);
        fill_rect(x + 1, y + 1, widget->w - 2, widget->h - 2, 8, 8, 20);

        // Gdy tekst jest dłuższy niż pole, pokazujemy jego KONIEC (tam, gdzie się pisze).
        // Przycinamy do wnętrza pola - ale nie szerzej, niż pozwala okno przycinania samego okna.
        int text_w = text_width(font_normal, widget->buffer), room = widget->w - 16;
        int shift = text_w > room ? text_w - room : 0;
        int saved_x0 = clip_x0, saved_y0 = clip_y0, saved_x1 = clip_x1, saved_y1 = clip_y1;
        int left = x + 4, right = x + widget->w - 4;
        if (left < saved_x0) left = saved_x0;
        if (right > saved_x1) right = saved_x1;
        screen_set_clip(left, saved_y0, right - left, saved_y1 - saved_y0);
        draw_text(x + 6 - shift, y + 4, widget->buffer, 255, 255, 255);
        // Kursor miga dwa razy na sekundę - tylko w polu, które ma fokus
        if (focused && (global_ticks / 25) % 2 == 0) fill_rect(x + 6 - shift + text_w + 1, y + 4, 2, 16, 255, 215, 0);
        clip_x0 = saved_x0; clip_y0 = saved_y0; clip_x1 = saved_x1; clip_y1 = saved_y1;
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
    screen_set_clip(cx, cy, cw, ch);
    if (window->draw != 0) window->draw(window, cx, cy, cw, ch);
    for (int i = 0; i < window->widget_count; i++) draw_widget(window, i, cx, cy, on_top);
    screen_reset_clip();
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

// =====================================================================
// OKNA GRY
// =====================================================================
static Window* game_windows[3];

// --- Dyplomacja: dwie decyzje, dwa przyciski ---
static void draw_diplomacy(Window* window, int cx, int cy, int cw, int ch) {
    (void)window; (void)cw; (void)ch;
    draw_text(cx + 12, cy + 10, "Poselstwo Barbarzyńców czeka przed bramą.", 255, 255, 255);
    draw_text(cx + 12, cy + 34, "\"Oddajcie 50 sztuk złota, a odejdziemy w pokoju.\"", 255, 215, 0);
    draw_text(cx + 12, cy + 108, "Ten napis jest celowo za długi i urywa się dokładnie na krawędzi okna, nie zalewając sąsiada.", 160, 160, 180);
}

static void pay_tribute(Window* window, Widget* widget) {
    (void)widget;
    if (gold >= 50) {
        gold_add(-50);
        sound_effect(SOUND_COIN, 800, 10);
        game_message("Zapłaciłeś 50 sztuk złota. Barbarzyńcy odchodzą.");
        wm_hide(window);
    } else {
        game_message("Skarbiec jest pusty - nie masz 50 sztuk złota!");
    }
}

static void refuse_tribute(Window* window, Widget* widget) {
    (void)widget;
    game_message("Odmówiłeś. Barbarzyńcy ruszają na Stolicę!");
    push_event(EV_INVADE);                  // To samo zdarzenie, które zgłasza klawisz J
    wm_hide(window);
}

// --- Miasto: przyciski, które robią to samo co klawisze R i B ---
static void draw_city(Window* window, int cx, int cy, int cw, int ch) {
    (void)window; (void)cw; (void)ch;
    if (tiles_active()) tiles_draw_sprite(SPRITE_CAPITAL, cx + 12, cy + 10, 0, 0, 0, 0);
    draw_text_font(font_big, cx + 40, cy + 2, "Stolica", 255, 215, 0);
    char line[48];
    ksnprintf(line, sizeof(line), "Skarbiec: %d sztuk złota", gold);
    draw_text(cx + 12, cy + 44, line, 255, 255, 255);
}

static void recruit_clicked(Window* window, Widget* widget) { (void)window; (void)widget; push_event(EV_RECRUIT); }
static void build_clicked(Window* window, Widget* widget)   { (void)window; (void)widget; push_event(EV_BUILD_CITY); }

// --- Kancelaria: pole tekstowe i kronika wpisanych rozkazów ---
#define SCROLL_LINES 5
static char scroll[SCROLL_LINES][64];       // Ostatnie wpisy; nowe dopisujemy na końcu
static int scroll_count = 0;
static char order_text[64];                 // Tu pisze pole tekstowe

static void draw_chancery(Window* window, int cx, int cy, int cw, int ch) {
    (void)window; (void)cw; (void)ch;
    draw_text(cx + 12, cy + 8, "Kronika rozkazów:", 255, 215, 0);
    for (int i = 0; i < scroll_count; i++) draw_text(cx + 12, cy + 28 + i * 18, scroll[i], 255, 255, 255);
    if (scroll_count == 0) draw_text(cx + 12, cy + 28, "(pusto - kliknij pole poniżej i napisz rozkaz)", 160, 160, 180);
}

// Dopisuje wiersz do kroniki; gdy jest pełna, najstarszy wpis wypada
static void chancery_note(const char* text) {
    if (scroll_count == SCROLL_LINES) {
        for (int i = 1; i < SCROLL_LINES; i++) for (int k = 0; k < 64; k++) scroll[i - 1][k] = scroll[i][k];
        scroll_count--;
    }
    int k = 0;
    for (; k < 63 && text[k] != 0; k++) scroll[scroll_count][k] = text[k];
    scroll[scroll_count][k] = 0;
    scroll_count++;
}

static void send_order(Window* window, Widget* widget) {
    (void)window; (void)widget;
    if (order_text[0] == 0) return;
    chancery_note(order_text);
    kprintf("[%u] Kancelaria: rozkaz \"%s\"\n", global_ticks, order_text);

    // Od rozdziału 7 rozkazy coś znaczą. Odpowiedź trafia do kroniki jako następny wiersz.
    char reply[64];
    reply[0] = 0;
    if (orders_execute(order_text, reply, sizeof(reply))) { if (reply[0] != 0) chancery_note(reply); }
    else game_message("Rozkaz zapisany w kronice: %s", order_text);
    order_text[0] = 0;                      // Pole gotowe na następny rozkaz
}

// Spacja: Kancelaria wychodzi na wierzch, a jej pole tekstowe od razu ma fokus - można pisać.
void wm_command_line() {
    Window* window = game_windows[2];
    if (window == 0) return;
    wm_show(window);
    for (int i = 0; i < window->widget_count; i++) if (window->widgets[i].kind == WIDGET_TEXT) window->focus = i;
    update_text_mode();
}

void wm_demo_init() {
    Window* w = wm_create("Dyplomacja", 380, 110, 400, 170, draw_diplomacy);
    wm_add_button(w, 12, 66, 180, "Zapłać 50 sztuk złota", pay_tribute);
    wm_add_button(w, 204, 66, 180, "Odmów", refuse_tribute);
    game_windows[0] = w;

    w = wm_create("Miasto", 470, 220, 300, 150, draw_city);
    wm_add_button(w, 12, 68, 272, "Rekrutuj wojownika", recruit_clicked);
    wm_add_button(w, 12, 96, 272, "Załóż miasto przy Osadniku", build_clicked);
    game_windows[1] = w;

    w = wm_create("Kancelaria", 60, 300, 420, 200, draw_chancery);
    wm_add_label(w, 12, 128, "Rozkaz:");
    wm_add_text(w, 76, 124, 250, order_text, sizeof(order_text), send_order);
    wm_add_button(w, 334, 124, 70, "Wyślij", send_order);
    game_windows[2] = w;
}

void wm_demo_toggle(int which) {
    if (which < 0 || which > 2 || game_windows[which] == 0) return;
    wm_toggle(game_windows[which]);
    update_text_mode();
    kprintf("[%u] Okna: \"%s\" %s\n", global_ticks, game_windows[which]->title, game_windows[which]->visible ? "otwarte" : "zamknięte");
}
