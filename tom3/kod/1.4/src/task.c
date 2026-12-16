// --- PLIK: src/task.c ---
// Rozdwojenie Jaźni: wątki jądra i przełączanie między nimi.
// Od rozdziału 7.2 z wywłaszczaniem: wątek, który wykorzystał swój przydział czasu,
// traci procesor, czy tego chce, czy nie.

#include "kprintf.h"
#include "panic.h"
#include "heap.h"
#include "timer.h"
#include "irq.h"
#include "task.h"
#include "gdt.h"
#include "vmm.h"

// Przełącznik kontekstu z pliku switch.asm
extern void context_switch(Task* from, Task* to);

// Granice stosu jądra (kernel_entry.asm) - na nim działa wątek główny
extern char stack_bottom[], stack_top[];

static Task main_task;              // Wątek numer 0: to, co do tej pory było "całym jądrem"
static Task* current = 0;           // Wątek, który właśnie się wykonuje
static Task* idle_task = 0;         // Wątek bezczynności: dostaje procesor, gdy nikt inny go nie chce
static unsigned int next_id = 1;
static int slice_left = TIME_SLICE;         // Ile tyknięć zostało bieżącemu wątkowi
static unsigned int second_ticks = 0;       // Licznik tyknięć w bieżącej sekundzie

// WĄTEK BEZCZYNNOŚCI
// Gdy wszystkie wątki śpią, procesor też powinien odpocząć. Rozkaz hlt zatrzymuje go
// do najbliższego przerwania - prawdziwy procesor pobiera wtedy ułamek zwykłej mocy.
static void idle_thread(void* arg) {
    (void)arg;
    while (1) {
        __asm__ volatile("hlt");
    }
}

void tasking_init() {
    main_task.esp = 0;              // Zostanie wpisany przy pierwszym przełączeniu
    main_task.id = 0;
    main_task.name = "gra";
    main_task.state = TASK_RUNNING;
    main_task.entry = 0;
    main_task.arg = 0;
    main_task.stack = 0;
    main_task.switches = 1;
    main_task.cpu_ticks = 0;
    main_task.window_ticks = 0;
    main_task.cpu_percent = 0;
    main_task.wait_next = 0;
    main_task.waiting_for = 0;
    main_task.address_space = 0;
    main_task.next = &main_task;    // Kółko z jednym ogniwem
    current = &main_task;
    kprintf("Wątki: jądro jest od teraz wątkiem nr 0 (\"%s\")\n", main_task.name);

    idle_task = task_create("bezczynność", idle_thread, 0);
    if (idle_task == 0) panic("Za mało pamięci na wątek bezczynności");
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

// Wierzchołek stosu jądra danego wątku
static unsigned int kernel_stack_top(Task* task) {
    if (task->stack == 0) return (unsigned int)stack_top;      // Wątek główny: stos z kernel_entry.asm
    return (unsigned int)task->stack + TASK_STACK_SIZE;
}

// PLANISTA: wybiera następny gotowy wątek i oddaje mu procesor.
// UWAGA: wolno go wołać wyłącznie przy WYŁĄCZONYCH przerwaniach. Gdyby zegar wywłaszczył
// nas w połowie przełączania, planista wszedłby sam na siebie.
static void schedule() {
    Task* previous = current;
    if (previous->state == TASK_RUNNING) previous->state = TASK_READY;

    // Idziemy po kółku, zaczynając od sąsiada, i szukamy pierwszego gotowego wątku.
    // Wątek bezczynności pomijamy - on jest ostatnią deską ratunku, nie uczestnikiem kolejki.
    Task* next = 0;
    Task* candidate = previous;
    do {
        candidate = candidate->next;
        if (candidate->state == TASK_READY && candidate != idle_task) {
            next = candidate;
            break;
        }
    } while (candidate != previous);
    if (next == 0) next = idle_task;        // Nikt nie chce procesora

    next->state = TASK_RUNNING;
    slice_left = TIME_SLICE;                // Nowy przydział czasu
    if (next == previous) return;           // Nie ma komu oddać procesora

    next->switches++;
    current = next;

    // Jeśli nowy wątek działa (albo będzie działał) w pierścieniu 3, to przy najbliższym
    // przerwaniu procesor musi wiedzieć, gdzie jest JEGO stos jądra. Wpisujemy to do TSS.
    tss_set_kernel_stack(kernel_stack_top(next));

    // Każdy program użytkownika ma własny katalog stron. Zmiana wątku to także
    // (być może) zmiana całej dolnej połowy przestrzeni adresowej.
    vmm_switch_to(next->address_space);

    context_switch(previous, next);

    // Ta linia wykona się dopiero wtedy, gdy ktoś przełączy się Z POWROTEM na nas
    reap_dead_tasks();
}

void task_yield() {
    if (current == 0) return;               // Wątki jeszcze nie działają
    unsigned int flags = irq_save();
    schedule();
    irq_restore(flags);                     // Wracamy do stanu przerwań, w jakim nas zatrzymano
}

void task_sleep(unsigned int ticks) {
    unsigned int flags = irq_save();
    current->wake_tick = global_ticks + ticks;
    current->state = TASK_SLEEPING;         // Planista nie wybierze nas, dopóki zegar nas nie obudzi
    schedule();
    irq_restore(flags);
}

// KOLEJKI OCZEKIWANIA
void wait_queue_sleep(WaitQueue* queue) {
    // Stajemy na końcu kolejki...
    current->wait_next = 0;
    if (queue->tail != 0) queue->tail->wait_next = current; else queue->head = current;
    queue->tail = current;

    // ...i oddajemy procesor. Planista pominie nas, dopóki ktoś nie zmieni naszego stanu.
    current->state = TASK_BLOCKED;
    schedule();
}

int wait_queue_wake_one(WaitQueue* queue) {
    Task* task = queue->head;
    if (task == 0) return 0;                // Nikt nie czeka

    queue->head = task->wait_next;
    if (queue->head == 0) queue->tail = 0;
    task->wait_next = 0;
    task->state = TASK_READY;               // Planista znów bierze go pod uwagę
    return 1;
}

// KARUZELA: woła ją przerwanie zegara, sto razy na sekundę (przerwania są wtedy wyłączone)
void task_tick() {
    if (current == 0) return;

    // 1. Rozliczenie: to tyknięcie zastało przy pracy wątek 'current'
    current->cpu_ticks++;
    current->window_ticks++;

    // 2. Raz na sekundę zamieniamy liczniki na procenty (sekunda = 100 tyknięć,
    //    więc liczba tyknięć JEST procentem)
    if (++second_ticks == 100) {
        second_ticks = 0;
        Task* task = current;
        do {
            task->cpu_percent = task->window_ticks;
            task->window_ticks = 0;
            task = task->next;
        } while (task != current);
    }

    // 3. Pobudka: kto miał spać do teraz, staje się z powrotem gotowy
    int someone_woke = 0;
    Task* sleeper = current;
    do {
        if (sleeper->state == TASK_SLEEPING && (int)(global_ticks - sleeper->wake_tick) >= 0) {
            sleeper->state = TASK_READY;
            someone_woke = 1;
        }
        sleeper = sleeper->next;
    } while (sleeper != current);

    // 4. Wywłaszczenie: przydział czasu się skończył - następny, proszę!
    //    Wątkowi bezczynności odbieramy procesor natychmiast, gdy tylko ktoś się obudził.
    if (--slice_left <= 0 || (current == idle_task && someone_woke)) {
        schedule();
    }
}

void task_exit() {
    kprintf("[%u] Wątek nr %u (\"%s\") zakończył pracę\n", global_ticks, current->id, current->name);
    irq_save();                             // Przerwań już nie włączymy - ten wątek nie wróci
    current->state = TASK_DEAD;
    schedule();
    panic("task_exit: martwy wątek dostał procesor");    // Tu nie wolno nam nigdy dotrzeć
}

// Od tej funkcji zaczyna życie każdy nowy wątek
static void task_trampoline() {
    // Trafiamy tu prosto z planisty, a ten działa przy wyłączonych przerwaniach.
    // Nowy wątek musi je sobie włączyć sam - inaczej zegar nigdy by go nie wywłaszczył.
    reap_dead_tasks();
    __asm__ volatile("sti");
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
    task->cpu_ticks = 0;
    task->window_ticks = 0;
    task->cpu_percent = 0;
    task->wait_next = 0;
    task->waiting_for = 0;
    task->address_space = 0;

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

    // Wpinamy nowy wątek do kółka zaraz za bieżącym. Kółko czyta też planista wołany
    // z przerwania zegara, więc na czas tych dwóch linii zamykamy drzwi.
    unsigned int flags = irq_save();
    task->next = current->next;
    current->next = task;
    irq_restore(flags);

    kprintf("[%u] Nowy wątek nr %u (\"%s\"), stos %p-%p\n", global_ticks, task->id, task->name,
            task->stack, task->stack + TASK_STACK_SIZE - 1);
    return task;
}

int task_snapshot(TaskInfo* out, int max) {
    // Kopiujemy dane przy zamkniętych drzwiach: gdyby w połowie pętli zegar przełączył
    // wątek, a ten posprzątał martwego sąsiada, zostalibyśmy ze wskaźnikiem w próżnię.
    unsigned int flags = irq_save();
    int count = 0;
    Task* task = &main_task;
    do {
        if (count == max) break;
        out[count].id = task->id;
        out[count].name = task->name;
        out[count].state = task->state;
        out[count].switches = task->switches;
        out[count].cpu_percent = task->cpu_percent;
        count++;
        task = task->next;
    } while (task != &main_task);
    irq_restore(flags);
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
