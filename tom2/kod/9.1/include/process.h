// --- PLIK: include/process.h ---
// Poddani: programy działające w pierścieniu 3
#ifndef PROCESS_H_INCLUDED
#define PROCESS_H_INCLUDED

#define USER_CODE_BASE   0x00400000u     // Tu jądro umieszcza kod programu użytkownika
#define USER_STACK_PAGE  0xBFFFF000u     // Jedna strona stosu tuż pod granicą jądra
#define USER_STACK_TOP   0xC0000000u     // Wierzchołek stosu użytkownika

// Uruchamia program: kopiuje 'size' bajtów spod 'image' do strony użytkownika
// i tworzy wątek, który przejdzie do pierścienia 3. Zwraca 0, gdy się nie udało.
int process_start(const char* name, const unsigned char* image, unsigned int size);

int process_is_running();                   // Czy jakiś program użytkownika działa?
unsigned int process_counter();             // Licznik prowadzony przez program (odczyt z jego pamięci)

#endif
