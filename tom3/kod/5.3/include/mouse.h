// --- PLIK: include/mouse.h ---
#ifndef MOUSE_H_INCLUDED
#define MOUSE_H_INCLUDED

extern volatile int mouse_x;
extern volatile int mouse_y;
extern volatile int mouse_buttons;  // Stan przycisków: bit 0 lewy, bit 1 prawy, bit 2 środkowy

void mouse_init();
void mouse_handler_c();
void mouse_move(int delta_x, int delta_y);      // Przesuwa kursor (wspólne dla myszy PS/2 i USB)

#endif
