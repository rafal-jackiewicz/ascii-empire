// --- PLIK: include/process.h ---
// Poddani: programy działające w pierścieniu 3 - ich narodziny, życie i śmierć
#ifndef PROCESS_H_INCLUDED
#define PROCESS_H_INCLUDED
#include "types.h"

#include "task.h"
#include "sync.h"

#define MAX_PROCESSES     8              // Tyle programów użytkownika może istnieć naraz
#define PROCESS_MAX_FILES 8              // Tyle plików naraz może mieć otwartych jeden program
#define PROCESS_MAX_SOCKETS 4            // ...i tyle połączeń sieciowych

#define USER_CODE_BASE    0x00400000ul   // Pod ten adres Linker układa programy użytkownika (user/user.ld)
#define USER_NOTEBOOK     0x00800000ul   // "Notatnik": jedna strona pod stałym adresem, do pokazów
#define USER_STACK_PAGES  4              // Stos: 4 strony = 16 KB...
#define USER_STACK_TOP    0x00007FFFFFFFF000ul    // ...na samym szczycie dolnej połowy (ostatnia strona zostaje pusta)

// Stany miejsca w tablicy programów
#define PROCESS_FREE      0              // Miejsce wolne
#define PROCESS_RUNNING   1              // Program działa
#define PROCESS_ZOMBIE    2              // Program skończył, ale ktoś jeszcze nie odebrał jego wyniku

// Kto czeka na wynik programu
#define PARENT_NONE       0u             // Nikt: po zakończeniu miejsce od razu się zwalnia
#define PARENT_KERNEL     0xFFFFFFFFu    // Wątek jądra (odbierze wynik funkcją process_wait)

// Program użytkownika i jego wysłannik w świecie gry
typedef struct Process {
    int state;                              // PROCESS_FREE, PROCESS_RUNNING albo PROCESS_ZOMBIE
    unsigned int pid;                       // Numer programu (rośnie od 1)
    unsigned int parent;                    // Numer programu-rodzica, PARENT_NONE albo PARENT_KERNEL
    const char* name;
    char name_buffer[24];                   // Tu naprawdę leży nazwa (pole 'name' na nią wskazuje)
    Task* task;                             // Wątek jądra, który "nosi" ten program
    uptr address_space;                     // Jego prywatna przestrzeń adresowa (ramka z tablicą PML4)
    const unsigned char* image;             // Plik ELF wczytany do pamięci jądra (zwalniany po załadowaniu)...
    unsigned int image_size;                // ...i jego rozmiar
    uptr entry;                             // Adres pierwszej instrukcji (z nagłówka ELF)

    int files[PROCESS_MAX_FILES];           // Deskryptory programu: numery w tablicy plików VFS (-1 = wolny)
    void* sockets[PROCESS_MAX_SOCKETS];     // Gniazda programu: połączenia TCP albo słuchacze (0 = wolne)

    int exit_code;                          // Z jakim kodem program się zakończył (-1 = został zabity)
    Semaphore finished;                     // Podnoszony w chwili śmierci; na nim śpi czekający rodzic

    int civilization;                       // Numer cywilizacji (1-8): kolor wysłannika i osad
    int x, y;                               // Gdzie na mapie stoi wysłannik programu
    unsigned int moves;                     // Ile kroków zrobił
    unsigned int settlements;               // Ile osad założył
    unsigned int syscalls;                  // Ile razy program prosił jądro o cokolwiek
} Process;

// Uruchamia program o podanej nazwie: wczytuje plik /boot/<nazwa> przez VFS.
// 'parent' mówi, kto odbierze wynik. Zwraca numer programu albo 0, gdy się nie udało.
unsigned int process_spawn(const char* name, unsigned int parent);

// Czeka na koniec programu 'pid', którego rodzicem jest 'parent', i zwraca jego kod zakończenia.
// Zwraca -1, gdy takiego dziecka nie ma albo gdy program został zabity.
int process_wait(unsigned int pid, unsigned int parent);

Process* process_current();                 // Program wykonywany przez bieżący wątek (0 = to wątek jądra)
unsigned int process_count();               // Ile programów teraz działa
unsigned int process_total_settlements();   // Ile osad założyły razem działające programy

// Usługi świata gry, wołane z syscall.c
int process_look(Process* process, int dx, int dy);
int process_move(Process* process, int direction);
int process_build(Process* process);

// Dwa sposoby zakończenia programu wykonywanego przez bieżący wątek. Z żadnej z tych funkcji
// się nie wraca: zwalniają pamięć programu i kończą jego wątek.
void process_exit_current(int code);                    // Program sam poprosił o koniec (SYS_EXIT)
void process_kill_current(const char* format, ...) PRINTF_LIKE(1, 2);     // Jądro zabija program; powód trafia do dziennika

// Kolor cywilizacji o podanym numerze (dla wysłanników i osad)
void civilization_color(int civilization, int* r, int* g, int* b);

void processes_draw();                      // Rysuje wysłanników na mapie
void processes_report_memory();             // Klawisz 6: jak każdy program widzi "ten sam" adres
void process_cleanup_test();                // Klawisz Tab: 40 narodzin i śmierci, a potem bilans pamięci

#endif
