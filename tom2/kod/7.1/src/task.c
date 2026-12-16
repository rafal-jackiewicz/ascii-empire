// --- PLIK: src/task.c ---
// Rozdwojenie Jaźni: wątki jądra i przełączanie między nimi (wersja kooperacyjna -
// wątek pracuje tak długo, aż sam odda procesor)

#include "kprintf.h"
#include "panic.h"
#include "heap.h"
#include "timer.h"
#include "task.h"

// Przełącznik kontekstu z pliku switch.asm
extern void context_switch(Task* from, Task* to);

// Granice stosu jądra (kernel_entry.asm) - na nim działa wątek główny
extern char stack_bottom[], stack_top[];

static Task main_task;              // Wątek numer 0: to, co do tej pory było "całym jądrem"
static Task* current = 0;           // Wątek, który właśnie się wykonuje
static unsigned int next_id = 1;

void tasking_init() {
    main_task.esp = 0;              // Zostanie wpisany przy pierwszym przełączeniu
    main_task.id = 0;
    main_task.name = "gra";
    main_task.state = TASK_RUNNING;
    main_task.entry = 0;
    main_task.arg = 0;
    main_task.stack = 0;
    main_task.switches = 1;
    main_task.next = &main_task;    // Kółko z jednym ogniwem
    current = &main_task;
    kprintf("Wątki: jądro jest od teraz wątkiem nr 0 (\"%s\")\n", main_task.name);
}

Task* task_current() { return current; }

// Sprząta po zakończonych wątkach: wypina je z kółka i zwalnia ich pamięć.
// Wątek nie może posprzątać po sobie sam - musiałby zwolnić stos, na którym stoi.
static void reap_dead_tasks() {
    Task* previous = current;
    Task* task = current->next;
    while (task != current) {
        if (task->state == TASK_DEAD) {
            previous->next = task->next;
            Task* dead = task;
            task = task->next;
            free(dead->stack);
            free(dead);
            continue;
        }
        previous = task;
        task = task->next;
    }
}

// PLANISTA: wybiera następny gotowy wątek i oddaje mu procesor
static void schedule() {
    Task* previous = current;
    if (previous->state == TASK_RUNNING) previous->state = TASK_READY;

    // Idziemy po kółku, zaczynając od sąsiada. Jeśli nikt inny nie jest gotowy,
    // pętla zatoczy koło i wybierze z powrotem nas.
    Task* next = previous;
    do {
        next = next->next;
    } while (next->state != TASK_READY);

    next->state = TASK_RUNNING;
    if (next == previous) return;           // Nie ma komu oddać procesora

    next->switches++;
    current = next;
    context_switch(previous, next);

    // Ta linia wykona się dopiero wtedy, gdy ktoś przełączy się Z POWROTEM na nas
    reap_dead_tasks();
}

void task_yield() {
    if (current == 0) return;               // Wątki jeszcze nie działają
    schedule();
}

void task_exit() {
    kprintf("[%u] Wątek nr %u (\"%s\") zakończył pracę\n", global_ticks, current->id, current->name);
    current->state = TASK_DEAD;
    schedule();
    panic("task_exit: martwy wątek dostał procesor");    // Tu nie wolno nam nigdy dotrzeć
}

// Od tej funkcji zaczyna życie każdy nowy wątek
static void task_trampoline() {
    reap_dead_tasks();
    current->entry(current->arg);
    task_exit();                            // Funkcja wątku wróciła: kończymy go porządnie
}

Task* task_create(const char* name, void (*entry)(void* arg), void* arg) {
    Task* task = (Task*)malloc(sizeof(Task));
    if (task == 0) return 0;
    task->stack = (char*)malloc(TASK_STACK_SIZE);
    if (task->stack == 0) {
        free(task);
        return 0;
    }

    task->id = next_id++;
    task->name = name;
    task->state = TASK_READY;
    task->entry = entry;
    task->arg = arg;
    task->switches = 0;

    // PODRABIAMY STOS. Nowy wątek nigdy nie wywołał context_switch, ale jego stos
    // musi wyglądać tak, jakby to zrobił: cztery rejestry i adres powrotu.
    // Gdy planista pierwszy raz przełączy się na ten wątek, context_switch zdejmie
    // cztery zera do rejestrów i "wróci" prosto do funkcji task_trampoline.
    unsigned int* top = (unsigned int*)(task->stack + TASK_STACK_SIZE);
    *--top = 0;                                 // Adres powrotu z task_trampoline (nigdy nieużywany)
    *--top = (unsigned int)task_trampoline;     // Adres, pod który "wróci" context_switch
    *--top = 0;                                 // EBP = 0: tu kończy się ślad stosu
    *--top = 0;                                 // EBX
    *--top = 0;                                 // ESI
    *--top = 0;                                 // EDI
    task->esp = (unsigned int)top;

    // Wpinamy nowy wątek do kółka zaraz za bieżącym
    task->next = current->next;
    current->next = task;

    kprintf("[%u] Nowy wątek nr %u (\"%s\"), stos %p-%p\n", global_ticks, task->id, task->name,
            task->stack, task->stack + TASK_STACK_SIZE - 1);
    return task;
}

int task_snapshot(TaskInfo* out, int max) {
    int count = 0;
    Task* task = &main_task;
    do {
        if (count == max) break;
        out[count].id = task->id;
        out[count].name = task->name;
        out[count].state = task->state;
        out[count].switches = task->switches;
        count++;
        task = task->next;
    } while (task != &main_task);
    return count;
}

void task_stack_bounds(unsigned int* bottom, unsigned int* top) {
    if (current == 0 || current->stack == 0) {
        *bottom = (unsigned int)stack_bottom;
        *top = (unsigned int)stack_top;
    } else {
        *bottom = (unsigned int)current->stack;
        *top = (unsigned int)current->stack + TASK_STACK_SIZE;
    }
}
