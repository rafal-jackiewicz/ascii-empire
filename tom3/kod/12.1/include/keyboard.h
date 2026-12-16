// --- PLIK: include/keyboard.h ---
#ifndef KEYBOARD_H_INCLUDED
#define KEYBOARD_H_INCLUDED

void keyboard_handler_c();
extern volatile int keyboard_text_mode;         // 1 = klawisze stają się znakami (fokus ma pole tekstowe)
void keyboard_set_modifiers(int shift, int alt);    // Stan Shift i Alt z klawiatury USB
void keyboard_feed(unsigned char scancode);     // Kod klawisza (zestaw PS/2 nr 1) -> zdarzenie gry

#endif
