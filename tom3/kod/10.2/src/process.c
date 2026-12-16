// --- PLIK: src/process.c ---
// Poddani: programy użytkownika. Każdy ma własną przestrzeń adresową (rozdział 10.1),
// powstaje z pliku ELF (10.2), a od rozdziału 10.4 umie się zakończyć, uruchomić inny
// program i poczekać na jego wynik.

#include "tcp.h"
#include "kprintf.h"
#include "timer.h"
#include "font.h"
#include "text.h"
#include "pmm.h"
#include "vmm.h"
#include "map.h"
#include "tiles.h"
#include "game.h"
#include "task.h"
#include "sync.h"
#include "monitor.h"
#include "sysnum.h"
#include "vfs.h"
#include "smp.h"
#include "elf.h"
#include "heap.h"
#include "process.h"

// Brama do pierścienia 3 (plik usermode.asm)
extern void enter_user_mode(uptr entry, uptr user_stack);

static Process processes[MAX_PROCESSES];
static Spinlock table_lock = SPINLOCK_INIT;     // Pilnuje przydziału miejsc w tablicy
static unsigned int next_pid = 1;

// Osiem cywilizacji: kolor i miejsce startu wysłannika (przesunięcie względem Stolicy)
static const struct { unsigned char r, g, b; signed char dx, dy; } civilizations[MAX_PROCESSES] = {
    {   0, 255, 255,   4,  3 },     // 1: turkusowa
    { 255, 160,   0,  -5,  3 },     // 2: pomarańczowa
    { 255,  90, 200,   4, -6 },     // 3: różowa
    { 255, 255, 255,  -5, -6 },     // 4: biała
    { 180, 120, 255,   8,  0 },     // 5: fioletowa
    { 255, 240,  90,  -9,  0 },     // 6: żółta
    { 120, 200, 255,   0,  7 },     // 7: błękitna
    { 255, 120, 120,   0, -9 },     // 8: łososiowa
};

void civilization_color(int civilization, int* r, int* g, int* b) {
    int i = (civilization - 1) & 7;
    *r = civilizations[i].r;
    *g = civilizations[i].g;
    *b = civilizations[i].b;
}

Process* process_current() {
    Task* task = task_current();
    for (int i = 0; i < MAX_PROCESSES; i++) {
        if (processes[i].state == PROCESS_RUNNING && processes[i].task == task) return &processes[i];
    }
    return 0;
}

unsigned int process_count() {
    unsigned int count = 0;
    for (int i = 0; i < MAX_PROCESSES; i++) count += (processes[i].state == PROCESS_RUNNING);
    return count;
}

unsigned int process_total_settlements() {
    unsigned int total = 0;
    for (int i = 0; i < MAX_PROCESSES; i++) {
        if (processes[i].state == PROCESS_RUNNING) total += processes[i].settlements;
    }
    return total;
}

// Przydziela wyzerowaną ramkę i podpina ją pod adres użytkownika W PRZESTRZENI PROGRAMU.
// Zwraca adres ramki widziany przez okno jądra na RAM (żeby dało się do niej coś wpisać) albo 0.
static unsigned char* map_user_page(uptr space, uptr virtual_address) {
    uptr frame = pmm_alloc_frame();
    if (frame == 0) return 0;
    unsigned char* bytes = (unsigned char*)P2V(frame);
    for (int i = 0; i < PAGE_SIZE; i++) bytes[i] = 0;       // Żadnych resztek po poprzednim właścicielu
    if (!vmm_map_in(space, virtual_address, frame, PAGE_USER | PAGE_WRITABLE)) {
        pmm_free_frame(frame);
        return 0;
    }
    return bytes;
}

// Buduje pamięć programu w jego (jeszcze nieużywanej) przestrzeni adresowej
static int build_memory(Process* process) {
    uptr space = process->address_space;

    // Kod i dane: tym razem nie zgadujemy, ile stron i gdzie. Wszystko mówi plik ELF.
    const char* error = "";
    if (!elf_load(process->image, process->image_size, space, &process->entry, &error)) {
        kprintf("[%u] Program \"%s\": nie da się wczytać - %s\n", global_ticks, process->name, error);
        game_message("Program \"%s\": %s", process->name, error);
        return 0;
    }

    // Stos: 4 strony na szczycie dolnej połowy. Notatnik: jedna strona pod stałym adresem.
    for (int i = 0; i < USER_STACK_PAGES; i++) {
        if (map_user_page(space, USER_STACK_TOP - (i + 1) * PAGE_SIZE) == 0) return 0;
    }
    return map_user_page(space, USER_NOTEBOOK) != 0;
}

static void finish(Process* process, int code);

// Wątek jądra, który staje się programem użytkownika
static void user_thread(void* arg) {
    Process* process = (Process*)arg;
    process->task = task_current();         // Od tej linii process_current() rozpoznaje w tym wątku program

    // 1. Własna tablica PML4: górna połowa jak u jądra, dolna pusta
    process->address_space = vmm_create_address_space();
    int loaded = (process->address_space != 0 && build_memory(process));

    // Plik programu zrobił swoje: jego treść jest już w stronach programu. Oddajemy bufor.
    free((void*)process->image);
    process->image = 0;

    if (!loaded) {
        // Nie udało się: oddajemy wszystko, co zdążyliśmy przydzielić, i meldujemy porażkę
        // tak samo, jak melduje się śmierć programu - ktoś może już czekać na wynik.
        if (process->address_space != 0) vmm_destroy_address_space(process->address_space);
        process->address_space = 0;
        finish(process, -1);
    }

    uptr code_frame = 0;
    vmm_translate_in(process->address_space, USER_CODE_BASE, &code_frame);
    if (process->parent != PARENT_KERNEL) {     // Test sprzątania milczy - inaczej zalałby dziennik
        kprintf("[%u] Program \"%s\" nr %u: tablica PML4 w ramce %p, adres %p prowadzi do ramki %p, wejście pod %p\n",
                global_ticks, process->name, process->pid, (void*)process->address_space, (void*)USER_CODE_BASE, (void*)code_frame, (void*)process->entry);
    }

    // 2. Przypisujemy przestrzeń wątkowi (planista będzie ją odtąd wczytywał przy każdym
    //    przełączeniu na ten wątek) i wchodzimy do niej już teraz
    task_current()->address_space = process->address_space;
    vmm_switch_to(process->address_space);

    // 3. Skok bez powrotu: od tej linii wątek wykonuje kod użytkownika
    enter_user_mode(process->entry, USER_STACK_TOP);
}

unsigned int process_spawn(const char* name, unsigned int parent) {
    // Program to po prostu PLIK. Prosimy VFS, żeby wczytał go w całości do pamięci jądra.
    // Skąd plik naprawdę pochodzi - z modułu GRUB-a czy z dysku - to już nie nasza sprawa.
    // Nazwa zaczynająca się od ukośnika to pełna ścieżka (np. "/dysk/PROGRAMY/OSTROZNY.ELF");
    // gołą nazwę ("turniej") uzupełniamy po staremu do "/boot/<nazwa>".
    char path[64];
    if (name[0] == '/') {
        ksnprintf(path, sizeof(path), "%s", name);
        for (const char* c = name; *c != 0; c++) if (*c == '/') name = c + 1;   // Nazwą programu będzie ostatni człon ścieżki
    } else {
        ksnprintf(path, sizeof(path), "/boot/%s", name);
    }
    unsigned int image_size = 0;
    unsigned char* image = vfs_load_file(path, &image_size);
    if (image == 0) {
        kprintf("[%u] Nie ma programu \"%s\" (plik %s)\n", global_ticks, name, path);
        game_message("Nie ma programu o nazwie \"%s\".", name);
        return 0;
    }

    // Szukamy wolnego miejsca w tablicy. Robią to różne wątki, więc pod blokadą.
    Process* process = 0;
    spin_lock(&table_lock);
    for (int i = 0; i < MAX_PROCESSES; i++) {
        if (processes[i].state == PROCESS_FREE) {
            process = &processes[i];
            process->state = PROCESS_RUNNING;
            process->pid = next_pid++;
            process->civilization = i + 1;
            break;
        }
    }
    spin_unlock(&table_lock);
    if (process == 0) {
        free(image);
        game_message("Nie ma miejsca na kolejny program (jest już %d).", MAX_PROCESSES);
        return 0;
    }

    process->parent = parent;
    // Nazwę kopiujemy do struktury programu: napis od wywołującego może zniknąć, zanim program się skończy
    int n = 0;
    while (name[n] != 0 && n < (int)sizeof(process->name_buffer) - 1) { process->name_buffer[n] = name[n]; n++; }
    process->name_buffer[n] = 0;
    process->name = process->name_buffer;
    process->image = image;
    process->image_size = image_size;
    process->entry = 0;
    process->address_space = 0;
    process->exit_code = 0;
    for (int i = 0; i < PROCESS_MAX_FILES; i++) process->files[i] = -1;
    for (int i = 0; i < PROCESS_MAX_SOCKETS; i++) process->sockets[i] = 0;
    sem_init(&process->finished, 0);
    process->x = CAPITAL_X + civilizations[process->civilization - 1].dx;
    process->y = CAPITAL_Y + civilizations[process->civilization - 1].dy;
    process->moves = 0;
    process->settlements = 0;
    process->syscalls = 0;

    unsigned int pid = process->pid;        // Zapamiętujemy: program może skończyć się, zanim wrócimy
    // Pole 'task' wpisuje sam nowy wątek, w pierwszej linii user_thread. Gdybyśmy zapisywali tu wynik
    // task_create, zegar mógłby nas wywłaszczyć tuż przed zapisem - i program ruszyłby "niczyj".
    process->task = 0;
    Task* task = task_create(process->name, user_thread, process);
    if (task == 0) {
        free(image);
        process->state = PROCESS_FREE;
        return 0;
    }
    // Rada Wojenna: program użytkownika może pracować na dowolnym procesorze. Wolno nam na to pozwolić,
    // bo wszystko, czego dotyka w jądrze, jest chronione blokadami, które działają między procesorami.
    if (smp_spread && cpus_online > 1) task_set_cpu(task, CPU_ANY);
    return pid;
}

// ---------------------------------------------------------------------
// ŚMIERĆ PROGRAMU
// ---------------------------------------------------------------------

// Wspólne zakończenie dla obu rodzajów śmierci. Wołane na stosie jądra należącym do wątku
// tego programu, po zwolnieniu jego przestrzeni adresowej. Z tej funkcji się nie wraca.
static void finish(Process* process, int code) {
    spin_lock(&table_lock);
    process->exit_code = code;

    // Sieroty: programy, które uruchomił umierający, tracą rodzica. Nikt już nie odbierze
    // ich wyniku, więc te, które zdążyły się zakończyć, zwalniają miejsce od razu.
    for (int i = 0; i < MAX_PROCESSES; i++) {
        if (processes[i].state != PROCESS_FREE && processes[i].parent == process->pid) {
            processes[i].parent = PARENT_NONE;
            if (processes[i].state == PROCESS_ZOMBIE) processes[i].state = PROCESS_FREE;
        }
    }

    // Jeśli ktoś ma odebrać nasz wynik, zostajemy w tablicy jako "zombie": program już
    // nie działa i nie zajmuje pamięci, ale jego numer i kod zakończenia muszą przetrwać.
    process->state = (process->parent == PARENT_NONE) ? PROCESS_FREE : PROCESS_ZOMBIE;
    spin_unlock(&table_lock);

    sem_up(&process->finished);             // Budzimy rodzica, jeśli właśnie na nas czeka
    task_exit();
}

// Oddaje całą pamięć programu. Najpierw wychodzimy z jego przestrzeni adresowej do przestrzeni
// jądra - nie wolno zwalniać katalogu stron, z którego procesor właśnie korzysta.
static unsigned int release_address_space(Process* process) {
    // Pliki, których program nie zamknął, zamykamy za niego. Bez tego każdy zabity program
    // zostawiałby zajęte miejsca w tablicy otwartych plików - to też byłby wyciek.
    for (int i = 0; i < PROCESS_MAX_FILES; i++) {
        if (process->files[i] >= 0) {
            vfs_close(process->files[i]);
            process->files[i] = -1;
        }
    }
    // To samo z połączeniami sieciowymi: zabity program nie może zostawić po sobie otwartych gniazd.
    // Druga strona dostanie zwykłe "skończyłem nadawać" i nie będzie czekać w nieskończoność.
    for (int i = 0; i < PROCESS_MAX_SOCKETS; i++) {
        if (process->sockets[i] != 0) {
            tcp_close((TcpConnection*)process->sockets[i]);
            process->sockets[i] = 0;
        }
    }

    task_current()->address_space = 0;
    vmm_switch_to(0);
    unsigned int released = vmm_destroy_address_space(process->address_space);
    process->address_space = 0;
    return released;
}

// Program sam poprosił o koniec
void process_exit_current(int code) {
    Process* process = process_current();
    unsigned int released = release_address_space(process);
    if (process->parent != PARENT_KERNEL) {     // Test sprzątania milczy - inaczej zalałby dziennik
        kprintf("[%u] Program \"%s\" nr %u zakończył się z kodem %d (zwolniono %u ramek)\n",
                global_ticks, process->name, process->pid, code, released);
    }
    finish(process, code);
}

int process_wait(unsigned int pid, unsigned int parent) {
    // Szukamy dziecka o tym numerze. Czekać wolno tylko na WŁASNE dzieci.
    Process* child = 0;
    spin_lock(&table_lock);
    for (int i = 0; i < MAX_PROCESSES; i++) {
        if (processes[i].state != PROCESS_FREE && processes[i].pid == pid && processes[i].parent == parent) {
            child = &processes[i];
            break;
        }
    }
    spin_unlock(&table_lock);
    if (child == 0) return -1;

    sem_down(&child->finished);             // Śpimy do śmierci dziecka (albo nie śpimy wcale, jeśli już nie żyje)

    int code = child->exit_code;
    child->state = PROCESS_FREE;            // Wynik odebrany: zombie znika, miejsce się zwalnia
    return code;
}

// EGZEKUCJA BUNTOWNIKA
// Wołana z procedury wyjątku albo z wywołania systemowego. Gra i pozostałe wątki działają dalej.
void process_kill_current(const char* format, ...) {
    Process* process = process_current();
    char reason[128];
    va_list args;
    va_start(args, format);
    kvsnprintf(reason, sizeof(reason), format, args);
    va_end(args);

    unsigned int released = release_address_space(process);
    if (process->parent != PARENT_KERNEL) {
        kprintf("[%u] Program \"%s\" nr %u ZABITY: %s (zwolniono %u ramek)\n", global_ticks, process->name, process->pid, reason, released);
        game_message("Program \"%s\" zabity: %s", process->name, reason);
    }
    finish(process, -1);                    // Kod -1: "nie dożył końca"
}

// ---------------------------------------------------------------------
// USŁUGI ŚWIATA GRY
// Program nie widzi mapy - widzi tylko to, co jądro zechce mu powiedzieć.
// ---------------------------------------------------------------------

int process_look(Process* process, int dx, int dy) {
    if (dx < -LOOK_RANGE || dx > LOOK_RANGE || dy < -LOOK_RANGE || dy > LOOK_RANGE) return -1;
    int x = process->x + dx, y = process->y + dy;
    if (x < 0 || x >= WORLD_TILES || y < 0 || y >= WORLD_TILES) return -1;

    Tile* tile = tile_at(x, y);
    int result = tile->terrain;
    if (tile->building != 0) result |= LOOK_BUILDING;
    return result;
}

int process_move(Process* process, int direction) {
    static const int step_x[4] = {  0, 0, -1, 1 };
    static const int step_y[4] = { -1, 1,  0, 0 };
    if (direction < 0 || direction > 3) return 0;

    int x = process->x + step_x[direction], y = process->y + step_y[direction];
    if (!is_walkable(x, y)) return 0;

    task_sleep(10);                         // Krok trwa 100 ms - o tempie gry decyduje jądro, nie program
    process->x = x;
    process->y = y;
    process->moves++;
    return 1;
}

int process_build(Process* process) {
    if (process->x == CAPITAL_X && process->y == CAPITAL_Y) return 0;
    task_sleep(50);                         // Budowa trwa pół sekundy

    // Dwa programy mogą chcieć zabudować to samo pole w tej samej chwili. "Sprawdź, czy wolne,
    // i zajmij" to znana nam sekcja krytyczna - wykonujemy ją pod blokadą.
    spin_lock(&table_lock);
    Tile* tile = tile_at(process->x, process->y);
    int free_tile = (tile->building == 0);
    if (free_tile) {
        tile->building = 1;
        map_tile_changed(process->x, process->y);       // Pętla gry musi odmalować to pole
        tile->owner = (unsigned char)process->civilization;
        process->settlements++;
    }
    spin_unlock(&table_lock);
    return free_tile;
}

void processes_draw() {
    for (int i = 0; i < MAX_PROCESSES; i++) {
        if (processes[i].state != PROCESS_RUNNING) continue;
        int r, g, b;
        civilization_color(processes[i].civilization, &r, &g, &b);
        draw_object_on_tile(processes[i].x, processes[i].y, SPRITE_EMISSARY, 1, (unsigned char*)font8x16['W' - 32], r, g, b);
    }
}

// POKAZ "OSOBNE ŚWIATY" (klawisz 6)
// Każdy program ma pod adresem USER_NOTEBOOK swój notatnik. Adres jest u wszystkich ten sam -
// a jednak za każdym stoi inna ramka pamięci i inna zawartość.
void processes_report_memory() {
    kprintf("[%u] Osobne światy: co każdy program ma pod adresem %p (kod) i %p (notatnik)\n",
            global_ticks, (void*)USER_CODE_BASE, (void*)USER_NOTEBOOK);
    for (int i = 0; i < MAX_PROCESSES; i++) {
        Process* process = &processes[i];
        if (process->state != PROCESS_RUNNING || process->address_space == 0) continue;
        uptr code_frame = 0, notebook_frame = 0;
        if (!vmm_translate_in(process->address_space, USER_CODE_BASE, &code_frame)) continue;
        if (!vmm_translate_in(process->address_space, USER_NOTEBOOK, &notebook_frame)) continue;
        // Do cudzej przestrzeni adresowej nie zajrzymy przez adres użytkownika - ale znamy ramkę,
        // więc czytamy ją przez okno jądra na RAM
        unsigned int value = *(volatile unsigned int*)P2V(notebook_frame);
        kprintf("      program nr %u \"%s\": tablica PML4 %p, kod w ramce %p, notatnik w ramce %p, w notatniku liczba %u\n",
                process->pid, process->name, (void*)process->address_space, (void*)code_frame, (void*)notebook_frame, value);
    }
}

// TEST SPRZĄTANIA (klawisz Tab)
// Czterdzieści razy z rzędu uruchamiamy program i czekamy na jego koniec: na przemian taki,
// który kończy się sam, i taki, którego trzeba zabić. Każdy bierze od systemu katalog stron,
// tablice stron, strony kodu, danych i stosu, stos jądra i strukturę wątku.
// Jeśli po wszystkim brakuje choć jednej ramki albo jednego bloku sterty - mamy wyciek.
static volatile int cleanup_running = 0;

static void cleanup_thread(void* arg) {
    (void)arg;
    HeapStats heap_before, heap_after;
    heap_get_stats(&heap_before);
    unsigned int frames_before = pmm_free_count();
    unsigned int start_tick = global_ticks;
    int good = 0, killed = 0, wrong = 0;

    for (int round = 0; round < 40; round++) {
        int honest = (round % 2 == 0);
        unsigned int pid = process_spawn(honest ? "krotki" : "bunt_null", PARENT_KERNEL);
        if (pid == 0) { wrong++; continue; }
        int code = process_wait(pid, PARENT_KERNEL);
        if (honest && code == 7) good++;
        else if (!honest && code == -1) killed++;
        else wrong++;
    }

    sleep(10);                              // Chwila na posprzątanie po ostatnim wątku
    heap_get_stats(&heap_after);
    unsigned int frames_after = pmm_free_count();
    int leaked_frames = (int)frames_before - (int)frames_after;
    int leaked_blocks = (int)heap_after.used_blocks - (int)heap_before.used_blocks;

    kprintf("[%u] Test sprzątania: 40 programów w %u ms; %d zakończyło się kodem 7, %d zabito, %d błędów\n",
            global_ticks, (global_ticks - start_tick) * 10, good, killed, wrong);
    kprintf("      wolne ramki przed: %u, po: %u; zajęte bloki sterty przed: %u, po: %u\n",
            frames_before, frames_after, heap_before.used_blocks, heap_after.used_blocks);
    kprintf("[%u] Test sprzątania: %s\n", global_ticks,
            (leaked_frames == 0 && leaked_blocks == 0 && wrong == 0) ? "ZALICZONY - nic nie wyciekło" : "BŁĄD!");
    game_message("Test sprzątania: 40 programów, wyciek: %d ramek, %d bloków sterty", leaked_frames, leaked_blocks);
    cleanup_running = 0;
}

void process_cleanup_test() {
    if (cleanup_running) return;
    cleanup_running = 1;
    task_create("sprzątacz", cleanup_thread, 0);
}
