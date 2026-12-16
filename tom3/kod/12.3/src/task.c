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
#include "syscall.h"
#include "vmm.h"
#include "cpu.h"
#include "irqchip.h"
#include "smp.h"

// Przełącznik kontekstu z pliku switch.asm
extern void context_switch(Task* from, Task* to);

// Granice stosu jądra (kernel_entry.asm) - na nim działa wątek główny
extern char stack_bottom[], stack_top[];

static Task main_task;              // Wątek numer 0: to, co do tej pory było "całym jądrem"
static unsigned int next_id = 1;
static unsigned int second_ticks = 0;       // Licznik tyknięć w bieżącej sekundzie (liczy procesor 0)

// DANE PER-PROCESOR. W tomie 2 były tu trzy zwykłe zmienne: "bieżący wątek", "wątek bezczynności"
// i "ile zostało przydziału". Teraz każdy procesor ma własny komplet.
Cpu cpus[MAX_CPUS];
volatile unsigned int cpus_online = 1;
static unsigned char apic_to_cpu[256];      // Numer Local APIC -> numer procesora (domyślnie 0)

int cpu_index() {
    return apic_mode ? apic_to_cpu[lapic_id() & 0xFF] : 0;
}

void cpu_register(int index, unsigned int apic_id) {
    apic_to_cpu[apic_id & 0xFF] = (unsigned char)index;
    cpus[index].apic_id = apic_id;
}

// BLOKADA PLANISTY: jedna na całego planistę. Trzyma ją zawsze ten procesor, który właśnie
// zagląda do kółka wątków albo zmienia czyjś stan. Co ważne: trzymamy ją także PRZEZ przełączenie
// kontekstu. Zakłada ją wątek, który oddaje procesor, a zdejmuje wątek, który go dostaje.
// Bez tego drugi procesor mógłby wybrać wątek "gotowy", zanim pierwszy skończy zapisywać jego rejestry.
static volatile int sched_locked = 0;

unsigned int sched_enter() {
    unsigned long flags = irq_save();
    while (atomic_exchange(&sched_locked, 1) != 0) {                // Tu naprawdę się kręcimy: drugi procesor zaraz skończy
        tlb_poll();
        cpu_pause();
    }
    return flags;
}

void sched_leave(unsigned int flags) {
    sched_locked = 0;
    irq_restore(flags);
}

// Dane procesora, który wykonuje ten kod. Wołać tylko przy wyłączonych przerwaniach.
static Cpu* this_cpu() { return &cpus[cpu_index()]; }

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
    main_task.rsp = 0;              // Zostanie wpisany przy pierwszym przełączeniu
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
    main_task.cpu = 0;              // Gra zostaje na procesorze startowym
    main_task.on_cpu = 0;
    main_task.is_idle = 0;
    main_task.next = &main_task;    // Kółko z jednym ogniwem
    cpus[0].online = 1;
    cpus[0].current = &main_task;
    cpus[0].slice_left = TIME_SLICE;

    kprintf("Wątki: jądro jest od teraz wątkiem nr 0 (\"%s\")\n", main_task.name);

    Task* idle = task_create("bezczynność", idle_thread, 0);
    if (idle == 0) panic("Za mało pamięci na wątek bezczynności");
    idle->is_idle = 1;
    cpus[0].idle = idle;
}

// Bieżący wątek zależy od tego, KTÓRY procesor pyta. Odpowiedź trzeba odczytać przy wyłączonych
// przerwaniach: między "który to procesor?" a "co on wykonuje?" nie wolno nam się przenieść.
Task* task_current() {
    unsigned long flags = irq_save();
    Task* task = this_cpu()->current;
    irq_restore(flags);
    return task;
}

void task_set_cpu(Task* task, int cpu) {
    unsigned int flags = sched_enter();
    task->cpu = cpu;
    sched_leave(flags);
}

// Świeżo obudzony procesor wykonuje już jakiś kod na jakimś stosie. Robimy z tego przebiegu jego
// wątek bezczynności - dokładnie tak, jak tasking_init() zrobiło z jądra wątek numer 0.
// Woła to procesor startowy, ZANIM obudzi nowy procesor.
void task_attach_idle(int cpu, char* stack) {
    static const char* names[MAX_CPUS] = { "bezczynność", "bezczynność 1", "bezczynność 2", "bezczynność 3",
                                           "bezczynność 4", "bezczynność 5", "bezczynność 6", "bezczynność 7" };
    Task* task = (Task*)malloc(sizeof(Task));
    if (task == 0) panic("Za mało pamięci na wątek bezczynności kolejnego procesora");
    task->rsp = 0;
    task->id = next_id++;
    task->name = names[cpu];
    task->state = TASK_RUNNING;
    task->entry = 0;
    task->arg = 0;
    task->stack = stack;
    task->switches = 1;
    task->cpu_ticks = 0;
    task->window_ticks = 0;
    task->cpu_percent = 0;
    task->wait_next = 0;
    task->waiting_for = 0;
    task->address_space = 0;
    task->cpu = cpu;
    task->on_cpu = cpu;
    task->is_idle = 1;

    unsigned int flags = sched_enter();
    task->next = main_task.next;
    main_task.next = task;
    cpus[cpu].current = task;
    cpus[cpu].idle = task;
    cpus[cpu].slice_left = TIME_SLICE;
    sched_leave(flags);
}

// Sprząta po zakończonych wątkach: wypina je z kółka i zwalnia ich pamięć.
// Wątek nie może posprzątać po sobie sam - musiałby zwolnić stos, na którym stoi.
static void reap_dead_tasks() {
    // Zaczynamy od wątku głównego (on nigdy nie umiera). Wołane pod blokadą planisty.
    Task* previous = &main_task;
    Task* task = main_task.next;
    while (task != &main_task) {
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
static uptr kernel_stack_top(Task* task) {
    if (task->stack == 0) return (uptr)stack_top;      // Wątek główny: stos z kernel_entry.asm
    return (uptr)task->stack + TASK_STACK_SIZE;
}

// PLANISTA: wybiera następny gotowy wątek i oddaje mu procesor.
// UWAGA: wolno go wołać wyłącznie pod blokadą planisty (czyli także przy wyłączonych przerwaniach).
// Działa na tym procesorze, który go woła - każdy procesor planuje sam dla siebie,
// ale wszystkie wybierają z jednego, wspólnego kółka.
static void schedule() {
    int me = cpu_index();
    Cpu* cpu = &cpus[me];
    Task* previous = cpu->current;
    if (previous->state == TASK_RUNNING) previous->state = TASK_READY;

    // Idziemy po kółku, zaczynając od sąsiada, i szukamy pierwszego gotowego wątku, który WOLNO
    // nam wziąć: przypisanego do tego procesora albo do dowolnego. Wątki bezczynności pomijamy.
    Task* next = 0;
    Task* candidate = previous;
    do {
        candidate = candidate->next;
        if (candidate->state == TASK_READY && !candidate->is_idle && (candidate->cpu == CPU_ANY || candidate->cpu == me)) {
            next = candidate;
            break;
        }
    } while (candidate != previous);
    if (next == 0) next = cpu->idle;        // Nikt nie chce tego procesora

    next->state = TASK_RUNNING;             // Od tej chwili żaden inny procesor go nie wybierze
    next->on_cpu = me;
    cpu->slice_left = TIME_SLICE;           // Nowy przydział czasu
    if (next == previous) return;           // Nie ma komu oddać procesora

    next->switches++;
    cpu->current = next;

    // Jeśli nowy wątek działa (albo będzie działał) w pierścieniu 3, to przy najbliższym
    // przerwaniu procesor musi wiedzieć, gdzie jest JEGO stos jądra. Każdy procesor ma własną TSS.
    tss_set_kernel_stack(me, kernel_stack_top(next));
    syscall_set_kernel_stack(me, kernel_stack_top(next));   // To samo dla wejść rozkazem syscall, który do TSS nie zagląda

    // Każdy program użytkownika ma własny katalog stron. Rejestr CR3 też jest osobny w każdym procesorze.
    vmm_switch_to(next->address_space);

    context_switch(previous, next);

    // Ta linia wykona się dopiero wtedy, gdy ktoś przełączy się Z POWROTEM na nas - być może
    // na INNYM procesorze niż ten, na którym zasnęliśmy. Blokadę planisty nadal ktoś trzyma: teraz my.
    reap_dead_tasks();
}

void task_yield() {
    if (cpus[0].current == 0) return;       // Wątki jeszcze nie działają
    unsigned int flags = sched_enter();
    schedule();
    sched_leave(flags);                     // Wracamy do stanu przerwań, w jakim nas zatrzymano
}

void task_sleep(unsigned int ticks) {
    unsigned int flags = sched_enter();
    Task* current = this_cpu()->current;
    current->wake_tick = global_ticks + ticks;
    current->state = TASK_SLEEPING;         // Planista nie wybierze nas, dopóki zegar nas nie obudzi
    schedule();
    sched_leave(flags);
}

// KOLEJKI OCZEKIWANIA
void wait_queue_sleep(WaitQueue* queue) {
    Task* current = this_cpu()->current;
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

    // Jeśli obudzony wątek ma pracować na INNYM procesorze, a ten akurat śpi, wysyłamy gońca.
    // Bez tego wątek czekałby do najbliższego tyknięcia zegara tamtego procesora - nawet 10 ms.
    // (To ten sam problem co "leniwe budzenie" dysku z tomu 2, tylko między procesorami.)
    int me = cpu_index();
    int target = task->cpu;
    if (target == CPU_ANY) {
        // Wątek bez przydziału: najchętniej wraca tam, gdzie pracował ostatnio; jeśli tamten
        // procesor jest zajęty, bierzemy dowolny, który akurat nie ma nic do roboty.
        target = task->on_cpu;
        if (!cpus[target].online || !cpus[target].current->is_idle) {
            for (int i = 0; i < MAX_CPUS; i++) {
                if (cpus[i].online && cpus[i].current->is_idle) { target = i; break; }
            }
        }
    }
    if (target != me && target >= 0 && target < MAX_CPUS && cpus[target].online && cpus[target].current->is_idle) {
        ipi_kick(target);
    }
    return 1;
}

// KARUZELA: woła ją przerwanie zegara KAŻDEGO procesora, sto razy na sekundę
void task_tick() {
    if (cpus[0].current == 0) return;
    unsigned int flags = sched_enter();     // Przerwania są już wyłączone; chodzi o blokadę
    int me = cpu_index();
    Cpu* cpu = &cpus[me];
    Task* current = cpu->current;

    // 1. Rozliczenie: to tyknięcie zastało przy pracy na tym procesorze wątek 'current'
    current->cpu_ticks++;
    current->window_ticks++;

    // Sprawy wspólne dla całego systemu załatwia tylko procesor 0 - inaczej robilibyśmy je kilka razy
    if (me == 0) {
        // 2. Raz na sekundę zamieniamy liczniki na procenty (sekunda = 100 tyknięć,
        //    więc liczba tyknięć JEST procentem)
        if (++second_ticks == 100) {
            second_ticks = 0;
            Task* task = &main_task;
            do {
                task->cpu_percent = task->window_ticks;
                task->window_ticks = 0;
                task = task->next;
            } while (task != &main_task);
        }

        // 3. Pobudka: kto miał spać do teraz, staje się z powrotem gotowy
        Task* sleeper = &main_task;
        do {
            if (sleeper->state == TASK_SLEEPING && (int)(global_ticks - sleeper->wake_tick) >= 0) sleeper->state = TASK_READY;
            sleeper = sleeper->next;
        } while (sleeper != &main_task);
    }

    // 4. Wywłaszczenie: przydział czasu się skończył - następny, proszę!
    //    Procesor, który nic nie robi, zagląda do kółka przy każdym tyknięciu: może ktoś się obudził.
    if (--cpu->slice_left <= 0 || current->is_idle) {
        schedule();
    }
    sched_leave(flags);
}

void task_exit() {
    Task* current = task_current();
    kprintf("[%u] Wątek nr %u (\"%s\") zakończył pracę\n", global_ticks, current->id, current->name);
    sched_enter();                          // Blokady już nie oddamy sami - zdejmie ją następny wątek
    current->state = TASK_DEAD;
    schedule();
    panic("task_exit: martwy wątek dostał procesor");    // Tu nie wolno nam nigdy dotrzeć
}

// Od tej funkcji zaczyna życie każdy nowy wątek
static void task_trampoline() {
    // Trafiamy tu prosto z planisty, a ten działa pod blokadą i przy wyłączonych przerwaniach.
    // Nowy wątek musi sam zdjąć blokadę i włączyć przerwania - nikt inny tego za niego nie zrobi.
    reap_dead_tasks();
    Task* current = this_cpu()->current;
    sched_locked = 0;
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
    task->cpu = 0;                  // Jak w tomie 2: nowy wątek pracuje na procesorze startowym...
    task->on_cpu = 0;               // ...dopóki ktoś nie wypuści go dalej funkcją task_set_cpu()
    task->is_idle = 0;

    // PODRABIAMY STOS. Nowy wątek nigdy nie wywołał context_switch, ale jego stos
    // musi wyglądać tak, jakby to zrobił: sześć rejestrów i adres powrotu.
    // Gdy planista pierwszy raz przełączy się na ten wątek, context_switch zdejmie
    // sześć zer do rejestrów i "wróci" prosto do funkcji task_trampoline.
    // Każda pozycja na stosie ma teraz 8 bajtów. Wierzchołek wyrównujemy do 16 bajtów:
    // tego wymaga umowa wywołań x86-64.
    uptr* top = (uptr*)(((uptr)task->stack + TASK_STACK_SIZE) & ~(uptr)15);
    *--top = 0;                                 // Adres powrotu z task_trampoline (nigdy nieużywany)
    *--top = (uptr)task_trampoline;             // Adres, pod który "wróci" context_switch
    *--top = 0;                                 // RBP = 0: tu kończy się ślad stosu
    *--top = 0;                                 // RBX
    *--top = 0;                                 // R12
    *--top = 0;                                 // R13
    *--top = 0;                                 // R14
    *--top = 0;                                 // R15
    task->rsp = (uptr)top;

    // Wpinamy nowy wątek do kółka zaraz za wątkiem głównym. Kółko czytają planisty wszystkich
    // procesorów, więc na czas tych dwóch linii bierzemy blokadę.
    unsigned int flags = sched_enter();
    task->next = main_task.next;
    main_task.next = task;
    sched_leave(flags);

    kprintf("[%u] Nowy wątek nr %u (\"%s\"), stos %p-%p\n", global_ticks, task->id, task->name,
            task->stack, task->stack + TASK_STACK_SIZE - 1);
    return task;
}

int task_snapshot(TaskInfo* out, int max) {
    // Kopiujemy dane przy zamkniętych drzwiach: gdyby w połowie pętli zegar przełączył
    // wątek, a ten posprzątał martwego sąsiada, zostalibyśmy ze wskaźnikiem w próżnię.
    unsigned int flags = sched_enter();
    int count = 0;
    Task* task = &main_task;
    do {
        if (count == max) break;
        out[count].id = task->id;
        out[count].name = task->name;
        out[count].state = task->state;
        out[count].switches = task->switches;
        out[count].cpu_percent = task->cpu_percent;
        out[count].cpu = task->cpu;
        out[count].on_cpu = task->on_cpu;
        out[count].is_idle = task->is_idle;
        count++;
        task = task->next;
    } while (task != &main_task);
    sched_leave(flags);
    return count;
}

void task_stack_bounds(uptr* bottom, uptr* top) {
    Task* current = cpus[0].current == 0 ? 0 : task_current();
    if (current == 0 || current->stack == 0) {
        *bottom = (uptr)stack_bottom;
        *top = (uptr)stack_top;
    } else {
        *bottom = (uptr)current->stack;
        *top = (uptr)current->stack + TASK_STACK_SIZE;
    }
}
