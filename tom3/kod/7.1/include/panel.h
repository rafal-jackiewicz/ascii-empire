// --- PLIK: include/panel.h ---
// Panel boczny: pas przy prawej krawędzi ekranu z najważniejszymi wiadomościami o grze
#ifndef PANEL_H_INCLUDED
#define PANEL_H_INCLUDED

#define PANEL_WIDTH 208             // Szerokość panelu w pikselach: 13 pól mapy

int  panel_x();                     // Współrzędna lewej krawędzi panelu (zależy od szerokości ekranu)
void panel_draw();                  // Rysuje panel: tura, data, skarbiec, armia, miniatura świata

#endif
