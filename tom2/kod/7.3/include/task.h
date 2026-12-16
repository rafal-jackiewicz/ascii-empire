// --- PLIK: include/task.h ---
// Rozdwojenie Jaźni: wątki jądra
#ifndef TASK_H_INCLUDED
#define TASK_H_INCLUDED

#define TASK_STACK_SIZE 16384       // Każdy wątek dostaje własny stos: 16 KB

// Stany wątku
#define TASK_READY    0             // Gotowy: czeka na swoją kolej
#define TASK_RUNNING  1             // Właśnie się wykonuje (taki wątek jest zawsze dokładnie jeden)
#define TASK_DEAD     2             // Zakończony: czeka na sprzątnięcie
#define TASK_SLEEPING 3             // Śpi: nie chce procesora aż do wskazanego tyknięcia zegara

// Wszystko, co jądro wie o jednym wątku
typedef struct Task {
    unsigned int esp;               // Zapamiętany wierzchołek stosu. MUSI być pierwszym polem (switch.asm!)
    unsigned int id;                // Numer wątku
    const char* name;               // Nazwa do raportów
    int state;                      // TASK_READY, TASK_RUNNING, TASK_DEAD albo TASK_SLEEPING
    unsigned int wake_tick;         // Dla śpiącego: przy którym tyknięciu zegara go obudzić
    void (*entry)(void* arg);       // Funkcja, którą wątek wykonuje
    void* arg;                      // Jej argument
    char* stack;                    // Początek pamięci stosu (0 dla wątku głównego - ma stos jądra)
    unsigned int switches;          // Ile razy wątek dostał procesor
    unsigned int cpu_ticks;         // Ile tyknięć zegara zastało ten wątek przy pracy (od startu)
    unsigned int window_ticks;      // To samo, ale liczone od początku bieżącej sekundy
    unsigned int cpu_percent;       // Udział w czasie procesora w POPRZEDNIEJ sekundzie (0-100)
    struct Task* next;              // Następny wątek w kółku
} Task;

// Zamienia dotychczasowy przebieg jądra w wątek numer 0 ("gra")
void tasking_init();

// Tworzy nowy wątek, który wykona entry(arg). Zwraca 0, gdy zabrakło pamięci.
Task* task_create(const char* name, void (*entry)(void* arg), void* arg);

// Oddaje procesor następnemu gotowemu wątkowi. Wraca, gdy znów przyjdzie nasza kolej.
void task_yield();

// Usypia bieżący wątek na podaną liczbę tyknięć zegara. Przez ten czas wątek
// nie dostaje procesora w ogóle - w odróżnieniu od kręcenia się w pętli z task_yield().
void task_sleep(unsigned int ticks);

// Woła ją procedura przerwania zegara przy każdym tyknięciu: rozlicza czas procesora
// i - gdy bieżący wątek wykorzystał swój przydział - przełącza na następny.
void task_tick();

#define TIME_SLICE 2                // Przydział czasu: 2 tyknięcia zegara = 20 ms

// Kończy bieżący wątek. Z tej funkcji się nie wraca.
void task_exit();

Task* task_current();               // Wątek, który właśnie się wykonuje

// Migawka listy wątków dla monitora na ekranie
typedef struct {
    unsigned int id;
    const char* name;
    int state;
    unsigned int switches;
    unsigned int cpu_percent;
} TaskInfo;

int task_snapshot(TaskInfo* out, int max);      // Zwraca liczbę wątków wpisanych do tablicy

// Granice stosu bieżącego wątku (dla śladu stosu w Kronikach Klęski)
void task_stack_bounds(unsigned int* bottom, unsigned int* top);

// Rysuje listę wątków w lewym górnym rogu ekranu (plik monitor.c)
void draw_task_panel();

#endif
