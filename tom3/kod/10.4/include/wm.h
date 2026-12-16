// --- PLIK: include/wm.h ---
// Okna Pałacu: menedżer okien - prostokąty, które leżą jeden na drugim, dają się przesuwać i klikać
#ifndef WM_H_INCLUDED
#define WM_H_INCLUDED

#define WM_MAX_WINDOWS 12              // W rozdziale 5 wystarczało 8; sieć dołożyła okna Lobby, Narady i tablicy wyników
#define WM_TITLE_HEIGHT 22          // Wysokość paska tytułu
#define WM_BORDER 2                 // Grubość ramki

typedef struct Window Window;

// KONTROLKI: gotowe klocki, z których składa się wnętrze okna
#define WIDGET_LABEL  1             // Etykieta: napis
#define WIDGET_BUTTON 2             // Przycisk: napis w ramce; kliknięcie woła funkcję
#define WIDGET_TEXT   3             // Pole tekstowe: jedna linia, do której można pisać
#define WM_MAX_WIDGETS 8

typedef struct Widget Widget;
struct Widget {
    int kind;
    int x, y, w, h;                 // Położenie we WNĘTRZU okna (liczone od jego lewego górnego rogu)
    const char* text;               // Napis etykiety albo przycisku
    char* buffer;                   // Pole tekstowe: miejsce na wpisywany tekst (UTF-8, zakończony zerem)...
    int capacity;                   // ...i jego rozmiar w bajtach
    void (*action)(Window* window, Widget* widget);     // Przycisk: co zrobić po kliknięciu; pole: po Enterze
};

struct Window {
    int used;
    int visible;
    int x, y, w, h;                 // Położenie i rozmiar CAŁEGO okna, razem z ramką i paskiem tytułu
    const char* title;
    // Rysuje wnętrze okna. (cx, cy) to lewy górny róg wnętrza na ekranie, (cw, ch) - jego rozmiar.
    // W chwili wywołania okno przycinania jest już zawężone do wnętrza.
    void (*draw)(Window* window, int cx, int cy, int cw, int ch);
    // Kliknięcie we wnętrzu; współrzędne liczone od lewego górnego rogu wnętrza. Może być 0.
    void (*click)(Window* window, int local_x, int local_y);
    void* data;                     // Dane właściciela okna
    Widget widgets[WM_MAX_WIDGETS];
    int widget_count;
    int focus;                      // Numer pola tekstowego, do którego trafiają klawisze; -1 = żadne
};

Window* wm_create(const char* title, int x, int y, int w, int h,
                  void (*draw)(Window*, int, int, int, int));
void wm_show(Window* window);       // Pokazuje okno i kładzie je na wierzchu
void wm_hide(Window* window);
void wm_toggle(Window* window);
void wm_raise(Window* window);      // Na wierzch stosu

// Dokładanie kontrolek do okna. Zwracają wskaźnik na kontrolkę (albo 0, gdy brak miejsca).
Widget* wm_add_label(Window* window, int x, int y, const char* text);
Widget* wm_add_button(Window* window, int x, int y, int w, const char* text, void (*action)(Window*, Widget*));
Widget* wm_add_text(Window* window, int x, int y, int w, char* buffer, int capacity, void (*action)(Window*, Widget*));

// Klawiatura. Gdy któreś pole tekstowe ma fokus, pętla gry oddaje menedżerowi znaki i trzy klawisze sterujące.
int  wm_text_focus();               // 1 = jakieś pole tekstowe czeka na klawisze
void wm_char(unsigned int code);    // Wpisany znak
void wm_key_enter();
void wm_key_backspace();
void wm_key_escape();               // Zabiera fokus polu tekstowemu

void wm_update();                   // Raz na klatkę: czyta mysz, przesuwa okna, rozdaje kliknięcia
void wm_draw();                     // Raz na klatkę: rysuje okna od spodu do wierzchu
int  wm_window_at(int x, int y);    // 1 = pod tym punktem ekranu leży jakieś okno (mapa nie powinna reagować)
int  wm_dragging();                 // 1 = trwa przeciąganie okna
int  wm_take_outside_click(int* x, int* y);     // Kliknięcie, którego nie przyjęło żadne okno (1 = było takie)
int  wm_close_top();                // Zamyka okno na wierzchu (klawisz Esc); 1 = coś zamknięto
Window* wm_top();                   // Okno na wierzchu albo 0
void wm_report();                   // Do dziennika: okna w kolejności od wierzchu

void wm_demo_init();                // Okna gry: Dyplomacja ([), Miasto (]) i Kancelaria (\)
void wm_demo_toggle(int which);
void wm_command_line();                 // Spacja: Kancelaria z fokusem w polu rozkazu

#endif
