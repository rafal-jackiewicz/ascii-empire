// --- PLIK: include/mouse.h ---
#ifndef MOUSE_H_INCLUDED
#define MOUSE_H_INCLUDED

extern volatile int mouse_x;
extern volatile int mouse_y;

void mouse_init();
void mouse_handler_c();

#endif
