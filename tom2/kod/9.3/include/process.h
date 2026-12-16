// --- PLIK: include/process.h ---
// Poddani: programy działające w pierścieniu 3
#ifndef PROCESS_H_INCLUDED
#define PROCESS_H_INCLUDED

#include "task.h"

#define USER_CODE_BASE    0x00400000u    // Tu jądro umieszcza kod programu użytkownika
#define USER_IMAGE_PAGES  16             // Program (kod + dane) dostaje 16 stron = 64 KB
#define USER_STACK_PAGES  4              // Stos: 4 strony = 16 KB...
#define USER_STACK_TOP    0xC0000000u    // ...tuż pod granicą jądra

// Program użytkownika i jego wysłannik w świecie gry
typedef struct Process {
    int active;                             // 1 = program działa
    const char* name;
    Task* task;                             // Wątek jądra, który "nosi" ten program
    const unsigned char* image;             // Skąd skopiować kod programu...
    unsigned int image_size;                // ...i ile bajtów
    unsigned int image_frames[USER_IMAGE_PAGES];    // Ramki z kodem i danymi
    unsigned int stack_frames[USER_STACK_PAGES];    // Ramki ze stosem

    int x, y;                               // Gdzie na mapie stoi wysłannik programu
    unsigned int moves;                     // Ile kroków zrobił
    unsigned int settlements;               // Ile osad założył
    unsigned int syscalls;                  // Ile razy program prosił jądro o cokolwiek
} Process;

// Uruchamia program z obrazu w pamięci jądra. Zwraca 0, gdy się nie udało.
int process_start(const char* name, const unsigned char* image, unsigned int size);

Process* process_current();                 // Program wykonywany przez bieżący wątek (0 = to wątek jądra)
Process* process_running();                 // Program, który teraz działa (0 = żaden)

// Usługi świata gry, wołane z syscall.c
int process_look(Process* process, int dx, int dy);
int process_move(Process* process, int direction);
int process_build(Process* process);

// Zabija program wykonywany przez bieżący wątek: zwalnia jego pamięć i kończy wątek.
// Z tej funkcji się nie wraca. Powód (jak w kprintf) trafia do dziennika i na ekran.
void process_kill_current(const char* format, ...);

void processes_draw();                      // Rysuje wysłannika na mapie

#endif
