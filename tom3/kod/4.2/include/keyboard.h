// --- PLIK: include/keyboard.h ---
#ifndef KEYBOARD_H_INCLUDED
#define KEYBOARD_H_INCLUDED

void keyboard_handler_c();
void keyboard_feed(unsigned char scancode);     // Kod klawisza (zestaw PS/2 nr 1) -> zdarzenie gry

#endif
