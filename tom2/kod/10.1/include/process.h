// --- PLIK: include/process.h ---
// Poddani: programy działające w pierścieniu 3, każdy we własnej przestrzeni adresowej
#ifndef PROCESS_H_INCLUDED
#define PROCESS_H_INCLUDED

#include "task.h"

#define MAX_PROCESSES     8              // Tyle programów użytkownika może działać naraz

#define USER_CODE_BASE    0x00400000u    // Tu jądro umieszcza kod programu użytkownika
#define USER_IMAGE_PAGES  16             // Program (kod + dane) dostaje 16 stron = 64 KB
#define USER_NOTEBOOK     0x00800000u    // "Notatnik": jedna strona pod stałym adresem, do pokazów
#define USER_STACK_PAGES  4              // Stos: 4 strony = 16 KB...
#define USER_STACK_TOP    0xC0000000u    // ...tuż pod granicą jądra

// Program użytkownika i jego wysłannik w świecie gry
typedef struct Process {
    int active;                             // 1 = program działa
    unsigned int pid;                       // Numer programu (rośnie od 1)
    const char* name;
    Task* task;                             // Wątek jądra, który "nosi" ten program
    unsigned int address_space;             // Jego prywatna przestrzeń adresowa (ramka z katalogiem stron)
    const unsigned char* image;             // Skąd skopiować kod programu...
    unsigned int image_size;                // ...i ile bajtów

    int civilization;                       // Numer cywilizacji (1-8): kolor wysłannika i osad
    int x, y;                               // Gdzie na mapie stoi wysłannik programu
    unsigned int moves;                     // Ile kroków zrobił
    unsigned int settlements;               // Ile osad założył
    unsigned int syscalls;                  // Ile razy program prosił jądro o cokolwiek
} Process;

// Uruchamia program z obrazu w pamięci jądra. Zwraca numer programu albo 0, gdy się nie udało.
unsigned int process_start(const char* name, const unsigned char* image, unsigned int size);

Process* process_current();                 // Program wykonywany przez bieżący wątek (0 = to wątek jądra)
unsigned int process_count();               // Ile programów teraz działa
unsigned int process_total_settlements();   // Ile osad założyły razem działające programy

// Usługi świata gry, wołane z syscall.c
int process_look(Process* process, int dx, int dy);
int process_move(Process* process, int direction);
int process_build(Process* process);

// Zabija program wykonywany przez bieżący wątek: zwalnia jego pamięć i kończy wątek.
// Z tej funkcji się nie wraca. Powód (jak w kprintf) trafia do dziennika i na ekran.
void process_kill_current(const char* format, ...);

// Kolor cywilizacji o podanym numerze (dla wysłanników i osad)
void civilization_color(int civilization, int* r, int* g, int* b);

void processes_draw();                      // Rysuje wysłanników na mapie
void processes_report_memory();             // Klawisz 6: jak każdy program widzi "ten sam" adres

#endif
