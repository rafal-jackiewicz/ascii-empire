// --- PLIK: include/task.h ---
// Rozdwojenie Jaźni: wątki jądra
#ifndef TASK_H_INCLUDED
#define TASK_H_INCLUDED

#define TASK_STACK_SIZE 16384       // Każdy wątek dostaje własny stos: 16 KB

// Stany wątku
#define TASK_READY    0             // Gotowy: czeka na swoją kolej
#define TASK_RUNNING  1             // Właśnie się wykonuje (taki wątek jest zawsze dokładnie jeden)
#define TASK_DEAD     2             // Zakończony: czeka na sprzątnięcie

// Wszystko, co jądro wie o jednym wątku
typedef struct Task {
    unsigned int esp;               // Zapamiętany wierzchołek stosu. MUSI być pierwszym polem (switch.asm!)
    unsigned int id;                // Numer wątku
    const char* name;               // Nazwa do raportów
    int state;                      // TASK_READY, TASK_RUNNING albo TASK_DEAD
    void (*entry)(void* arg);       // Funkcja, którą wątek wykonuje
    void* arg;                      // Jej argument
    char* stack;                    // Początek pamięci stosu (0 dla wątku głównego - ma stos jądra)
    unsigned int switches;          // Ile razy wątek dostał procesor
    struct Task* next;              // Następny wątek w kółku
} Task;

// Zamienia dotychczasowy przebieg jądra w wątek numer 0 ("gra")
void tasking_init();

// Tworzy nowy wątek, który wykona entry(arg). Zwraca 0, gdy zabrakło pamięci.
Task* task_create(const char* name, void (*entry)(void* arg), void* arg);

// Oddaje procesor następnemu gotowemu wątkowi. Wraca, gdy znów przyjdzie nasza kolej.
void task_yield();

// Kończy bieżący wątek. Z tej funkcji się nie wraca.
void task_exit();

Task* task_current();               // Wątek, który właśnie się wykonuje

// Migawka listy wątków dla monitora na ekranie
typedef struct {
    unsigned int id;
    const char* name;
    int state;
    unsigned int switches;
} TaskInfo;

int task_snapshot(TaskInfo* out, int max);      // Zwraca liczbę wątków wpisanych do tablicy

// Granice stosu bieżącego wątku (dla śladu stosu w Kronikach Klęski)
void task_stack_bounds(unsigned int* bottom, unsigned int* top);

// Rysuje listę wątków w lewym górnym rogu ekranu (plik monitor.c)
void draw_task_panel();

#endif
