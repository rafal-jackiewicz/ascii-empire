// --- PLIK: src/process.c ---
// Poddani: uruchamianie programu w pierścieniu 3 i jego wysłannik w świecie gry.
// Na razie umiemy prowadzić JEDEN program naraz - wszystkie chciałyby mieszkać
// pod tym samym adresem 0x00400000. Rozwiąże to dopiero rozdział 10.

#include "kprintf.h"
#include "timer.h"
#include "font.h"
#include "text.h"
#include "pmm.h"
#include "vmm.h"
#include "map.h"
#include "game.h"
#include "task.h"
#include "monitor.h"
#include "sysnum.h"
#include "process.h"

// Brama do pierścienia 3 (plik usermode.asm)
extern void enter_user_mode(unsigned int entry, unsigned int user_stack);

static Process the_process;                 // Jedyny program użytkownika

Process* process_running() { return the_process.active ? &the_process : 0; }

Process* process_current() {
    if (the_process.active && the_process.task == task_current()) return &the_process;
    return 0;
}

// Przydziela wyzerowaną ramkę i podpina ją pod adres użytkownika
static unsigned int map_user_page(unsigned int virtual_address) {
    unsigned int frame = pmm_alloc_frame();
    if (frame == 0) return 0;
    unsigned char* bytes = (unsigned char*)P2V(frame);
    for (int i = 0; i < PAGE_SIZE; i++) bytes[i] = 0;       // Żadnych resztek po poprzednim właścicielu
    if (!vmm_map(virtual_address, frame, PAGE_USER | PAGE_WRITABLE)) {
        pmm_free_frame(frame);
        return 0;
    }
    return frame;
}

// Wątek jądra, który staje się programem użytkownika
static void user_thread(void* arg) {
    Process* process = (Process*)arg;

    // 1. Pamięć programu: 16 stron od adresu 0x00400000 i 4 strony stosu pod granicą jądra.
    //    Strony są wyzerowane, więc zmienne globalne programu bez wartości początkowej
    //    (sekcja .bss, której w pliku binarnym nie ma) dostają zera za darmo.
    for (int i = 0; i < USER_IMAGE_PAGES; i++) {
        process->image_frames[i] = map_user_page(USER_CODE_BASE + i * PAGE_SIZE);
        if (process->image_frames[i] == 0) goto no_memory;
    }
    for (int i = 0; i < USER_STACK_PAGES; i++) {
        process->stack_frames[i] = map_user_page(USER_STACK_TOP - (i + 1) * PAGE_SIZE);
        if (process->stack_frames[i] == 0) goto no_memory;
    }

    // 2. Kopiujemy program. Strony są już podpięte, więc piszemy wprost pod adres użytkownika -
    //    jądro ma prawo czytać i pisać pamięć pierścienia 3.
    unsigned char* destination = (unsigned char*)USER_CODE_BASE;
    for (unsigned int i = 0; i < process->image_size; i++) destination[i] = process->image[i];

    kprintf("[%u] Program \"%s\": %u bajtów pod %p, stos pod %p. Przechodzę do pierścienia 3.\n",
            global_ticks, process->name, process->image_size, USER_CODE_BASE, USER_STACK_TOP - PAGE_SIZE);

    // 3. Skok bez powrotu: od tej linii wątek wykonuje kod użytkownika
    enter_user_mode(USER_CODE_BASE, USER_STACK_TOP);
    return;

no_memory:
    kprintf("[%u] Program \"%s\": brak pamięci\n", global_ticks, process->name);
    process->active = 0;
}

int process_start(const char* name, const unsigned char* image, unsigned int size) {
    if (the_process.active) {
        game_message("Program \"%s\" już działa - na razie umiemy prowadzić tylko jeden.", the_process.name);
        return 0;
    }
    if (size > USER_IMAGE_PAGES * PAGE_SIZE) return 0;

    the_process.active = 1;
    the_process.name = name;
    the_process.image = image;
    the_process.image_size = size;
    the_process.x = CAPITAL_X + 4;          // Wysłannik startuje kilka pól od Stolicy
    the_process.y = CAPITAL_Y + 3;
    the_process.moves = 0;
    the_process.settlements = 0;
    the_process.syscalls = 0;
    the_process.task = task_create(name, user_thread, &the_process);
    if (the_process.task == 0) the_process.active = 0;
    return the_process.active;
}

// Oddaje całą pamięć programu: odpina strony i zwalnia ramki
static unsigned int release_memory(Process* process) {
    unsigned int released = 0;
    for (int i = 0; i < USER_IMAGE_PAGES; i++) {
        if (process->image_frames[i] == 0) continue;
        vmm_unmap(USER_CODE_BASE + i * PAGE_SIZE);
        pmm_free_frame(process->image_frames[i]);
        process->image_frames[i] = 0;
        released++;
    }
    for (int i = 0; i < USER_STACK_PAGES; i++) {
        if (process->stack_frames[i] == 0) continue;
        vmm_unmap(USER_STACK_TOP - (i + 1) * PAGE_SIZE);
        pmm_free_frame(process->stack_frames[i]);
        process->stack_frames[i] = 0;
        released++;
    }
    return released;
}

// EGZEKUCJA BUNTOWNIKA
// Wołana z procedury wyjątku albo z wywołania systemowego - zawsze na stosie JĄDRA
// należącym do wątku tego programu. Dlatego możemy spokojnie zwolnić pamięć użytkownika
// i zakończyć wątek: gra i wszystkie pozostałe wątki działają dalej.
void process_kill_current(const char* format, ...) {
    Process* process = process_current();
    char reason[128];
    va_list args;
    va_start(args, format);
    kvsnprintf(reason, sizeof(reason), format, args);
    va_end(args);

    unsigned int released = release_memory(process);
    kprintf("[%u] Program \"%s\" ZABITY: %s (zwolniono %u ramek)\n", global_ticks, process->name, reason, released);
    game_message("Program \"%s\" zabity: %s", process->name, reason);

    process->active = 0;
    task_exit();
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
    Tile* tile = tile_at(process->x, process->y);
    if (tile->building != 0) return 0;      // Zajęte
    if (process->x == CAPITAL_X && process->y == CAPITAL_Y) return 0;

    task_sleep(50);                         // Budowa trwa pół sekundy
    tile->building = 1;
    tile->owner = 1;
    process->settlements++;
    kprintf("[%u] %s: osada nr %u na polu (%d, %d) po %u krokach\n", global_ticks, process->name,
            process->settlements, process->x, process->y, process->moves);
    return 1;
}

void processes_draw() {
    if (!the_process.active) return;
    // Wysłannik to litera W w turkusowym kolorze
    draw_symbol_on_tile(the_process.x, the_process.y, (unsigned char*)font8x16['W' - 32], 0, 255, 255);
}
