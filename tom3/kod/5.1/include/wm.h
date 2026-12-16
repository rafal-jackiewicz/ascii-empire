// --- PLIK: include/wm.h ---
// Okna Pałacu: menedżer okien - prostokąty, które leżą jeden na drugim, dają się przesuwać i klikać
#ifndef WM_H_INCLUDED
#define WM_H_INCLUDED

#define WM_MAX_WINDOWS 8
#define WM_TITLE_HEIGHT 22          // Wysokość paska tytułu
#define WM_BORDER 2                 // Grubość ramki

typedef struct Window Window;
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
};

Window* wm_create(const char* title, int x, int y, int w, int h,
                  void (*draw)(Window*, int, int, int, int));
void wm_show(Window* window);       // Pokazuje okno i kładzie je na wierzchu
void wm_hide(Window* window);
void wm_toggle(Window* window);
void wm_raise(Window* window);      // Na wierzch stosu

void wm_update();                   // Raz na klatkę: czyta mysz, przesuwa okna, rozdaje kliknięcia
void wm_draw();                     // Raz na klatkę: rysuje okna od spodu do wierzchu
int  wm_window_at(int x, int y);    // 1 = pod tym punktem ekranu leży jakieś okno (mapa nie powinna reagować)
int  wm_dragging();                 // 1 = trwa przeciąganie okna
void wm_report();                   // Do dziennika: okna w kolejności od wierzchu

void wm_demo_init();                // Dwa okna pokazowe (klawisze [ i ])
void wm_demo_toggle(int which);

#endif
