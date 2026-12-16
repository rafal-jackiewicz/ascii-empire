// --- PLIK: include/task.h ---
// Rozdwojenie Jaźni: wątki jądra
#ifndef TASK_H_INCLUDED
#define TASK_H_INCLUDED
#include "types.h"

#define TASK_STACK_SIZE 16384       // Każdy wątek dostaje własny stos: 16 KB

// Stany wątku
#define TASK_READY    0             // Gotowy: czeka na swoją kolej
#define TASK_RUNNING  1             // Właśnie się wykonuje (takich wątków jest tyle, ile pracujących procesorów)
#define TASK_DEAD     2             // Zakończony: czeka na sprzątnięcie
#define TASK_SLEEPING 3             // Śpi: nie chce procesora aż do wskazanego tyknięcia zegara
#define TASK_BLOCKED  4             // Czeka w kolejce, aż ktoś go obudzi (np. zwolni muteks)

// Wszystko, co jądro wie o jednym wątku
typedef struct Task {
    unsigned int esp;               // Zapamiętany wierzchołek stosu. MUSI być pierwszym polem (switch.asm!)
    unsigned int id;                // Numer wątku
    const char* name;               // Nazwa do raportów
    int state;                      // Jeden ze stanów TASK_...
    unsigned int wake_tick;         // Dla śpiącego: przy którym tyknięciu zegara go obudzić
    void (*entry)(void* arg);       // Funkcja, którą wątek wykonuje
    void* arg;                      // Jej argument
    char* stack;                    // Początek pamięci stosu (0 dla wątku głównego - ma stos jądra)
    unsigned int switches;          // Ile razy wątek dostał procesor
    unsigned int cpu_ticks;         // Ile tyknięć zegara zastało ten wątek przy pracy (od startu)
    unsigned int window_ticks;      // To samo, ale liczone od początku bieżącej sekundy
    unsigned int cpu_percent;       // Udział w czasie procesora w POPRZEDNIEJ sekundzie (0-100)
    struct Task* next;              // Następny wątek w kółku
    struct Task* wait_next;         // Następny wątek w kolejce oczekiwania (gdy stan = TASK_BLOCKED)
    void* waiting_for;              // Muteks, na który wątek czeka (0 = na żaden); patrz sync.c
    unsigned int address_space;     // Przestrzeń adresowa wątku (ramka z katalogiem stron); 0 = jądra
    int cpu;                        // Na którym procesorze wolno mu pracować; CPU_ANY = na dowolnym
    int on_cpu;                     // Na którym procesorze pracuje (albo pracował ostatnio)
    int is_idle;                    // 1 = wątek bezczynności któregoś procesora
} Task;

#define CPU_ANY (-1)

// KOLEJKA OCZEKIWANIA: lista wątków czekających na to samo zdarzenie, w kolejności przyjścia
typedef struct {
    Task* head;                     // Pierwszy czekający (zostanie obudzony jako pierwszy)
    Task* tail;                     // Ostatni czekający
} WaitQueue;

// BLOKADA PLANISTY. Kółko wątków, ich stany i kolejki oczekiwania czytają teraz różne procesory
// naraz - samo wyłączenie przerwań już nie wystarcza. sched_enter() wyłącza przerwania I zajmuje
// blokadę; zwraca poprzedni stan przerwań, który trzeba oddać funkcji sched_leave().
unsigned int sched_enter();
void sched_leave(unsigned int flags);

// Usypia bieżący wątek w kolejce. Wolno wołać tylko między sched_enter() a sched_leave().
void wait_queue_sleep(WaitQueue* queue);

// Budzi pierwszy wątek z kolejki. Zwraca 1, jeśli kogoś obudzono. Też tylko pod blokadą planisty.
int wait_queue_wake_one(WaitQueue* queue);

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

Task* task_current();               // Wątek, który właśnie się wykonuje (na procesorze, który o to pyta)

// Na którym procesorze wątek ma pracować: numer procesora albo CPU_ANY. Nowe wątki dostają
// procesor 0 - tak jak w tomie 2 - i dopiero ta funkcja wypuszcza je na pozostałe.
void task_set_cpu(Task* task, int cpu);

// Zamienia przebieg świeżo obudzonego procesora (i jego stos) w jego wątek bezczynności
void task_attach_idle(int cpu, char* stack);

// Migawka listy wątków dla monitora na ekranie
typedef struct {
    unsigned int id;
    const char* name;
    int state;
    unsigned int switches;
    unsigned int cpu_percent;
    int cpu;                        // Przypisanie do procesora (CPU_ANY = dowolny)
    int on_cpu;                     // Gdzie pracuje albo pracował ostatnio
    int is_idle;
} TaskInfo;

int task_snapshot(TaskInfo* out, int max);      // Zwraca liczbę wątków wpisanych do tablicy

// Granice stosu bieżącego wątku (dla śladu stosu w Kronikach Klęski)
void task_stack_bounds(unsigned int* bottom, unsigned int* top);

#endif
