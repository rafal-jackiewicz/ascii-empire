// --- PLIK: src/process.c ---
// Poddani: uruchamianie programu w pierścieniu 3.
// Na razie umiemy prowadzić JEDEN program naraz - wszystkie chciałyby mieszkać
// pod tym samym adresem 0x00400000. Rozwiąże to dopiero rozdział 10.

#include "kprintf.h"
#include "timer.h"
#include "pmm.h"
#include "vmm.h"
#include "task.h"
#include "monitor.h"
#include "process.h"

// Brama do pierścienia 3 (plik usermode.asm)
extern void enter_user_mode(unsigned int entry, unsigned int user_stack);

static volatile int running = 0;
static const char* program_name = 0;
static const unsigned char* program_image = 0;
static unsigned int program_size = 0;
static unsigned int code_frame = 0;         // Ramka z kodem programu (adres fizyczny)
static unsigned int stack_frame = 0;        // Ramka ze stosem programu

// Wątek jądra, który staje się programem użytkownika
static void user_thread(void* arg) {
    (void)arg;

    // 1. Dwie ramki: jedna na kod i dane, druga na stos. Zerujemy je - inaczej program
    //    mógłby czytać resztki cudzych danych, które zostały w pamięci.
    code_frame = pmm_alloc_frame();
    stack_frame = pmm_alloc_frame();
    if (code_frame == 0 || stack_frame == 0) {
        kprintf("[%u] Program \"%s\": brak pamięci\n", global_ticks, program_name);
        running = 0;
        return;
    }
    unsigned char* code = (unsigned char*)P2V(code_frame);
    unsigned char* stack = (unsigned char*)P2V(stack_frame);
    for (int i = 0; i < PAGE_SIZE; i++) { code[i] = 0; stack[i] = 0; }

    // 2. Kopiujemy program do jego ramki (piszemy przez okno jądra na RAM)
    for (unsigned int i = 0; i < program_size; i++) code[i] = program_image[i];

    // 3. Podpinamy obie ramki pod adresy użytkownika. Flaga PAGE_USER to cała różnica:
    //    bez niej pierścień 3 nie może strony ani czytać, ani wykonywać.
    vmm_map(USER_CODE_BASE, code_frame, PAGE_USER | PAGE_WRITABLE);
    vmm_map(USER_STACK_PAGE, stack_frame, PAGE_USER | PAGE_WRITABLE);

    kprintf("[%u] Program \"%s\" (%u bajtów): kod pod %p (ramka %p), stos pod %p. Przechodzę do pierścienia 3.\n",
            global_ticks, program_name, program_size, USER_CODE_BASE, code_frame, USER_STACK_PAGE);

    // 4. Skok bez powrotu: od tej linii wątek wykonuje kod użytkownika.
    //    Do jądra wróci już tylko przez przerwanie albo wyjątek.
    enter_user_mode(USER_CODE_BASE, USER_STACK_TOP);
}

int process_start(const char* name, const unsigned char* image, unsigned int size) {
    if (running) {
        game_message("Program \"%s\" już działa - na razie umiemy prowadzić tylko jeden.", program_name);
        return 0;
    }
    if (size > PAGE_SIZE) return 0;         // Program musi się zmieścić w jednej stronie

    running = 1;
    program_name = name;
    program_image = image;
    program_size = size;
    return task_create(name, user_thread, 0) != 0;
}

int process_is_running() { return running; }

// Licznik leży w pamięci programu pod adresem 0x00400800. Czytamy go przez okno jądra
// na ramkę, a nie przez adres użytkownika - ten sposób zadziała także wtedy,
// gdy każdy program dostanie własną przestrzeń adresową.
unsigned int process_counter() {
    if (!running || code_frame == 0) return 0;
    return *(volatile unsigned int*)(P2V(code_frame) + 0x800);
}
