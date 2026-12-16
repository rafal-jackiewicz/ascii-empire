// --- PLIK: user/ae.h ---
// Elementarz Poddanego: wszystko, z czego może korzystać program użytkownika.
// Część pierwsza to cienkie opakowania wywołań systemowych (jedna linia każde),
// część druga - funkcje biblioteki libae.a, które działają w całości po stronie programu.
#ifndef AE_H_INCLUDED
#define AE_H_INCLUDED

#include "sysnum.h"

// ---------------------------------------------------------------------
// CZĘŚĆ 1: ROZMOWA Z JĄDREM
// Umowa (od rozdziału 10.2): numer usługi w RAX, argumenty w RDI, RSI, RDX; wynik wraca w RAX.
// Argumenty są typu long, bo wskaźnik ma teraz 64 bity i w typie int by się nie zmieścił.
// ---------------------------------------------------------------------
static inline int syscall(long number, long a, long b, long c) {
    long result;
    // Rozkaz syscall niszczy dwa rejestry: w RCX zostawia adres powrotu, w R11 - flagi.
    // Kompilator musi o tym wiedzieć, inaczej trzymałby w nich własne zmienne.
    __asm__ volatile("syscall"
                     : "=a" (result)
                     : "a" (number), "D" (a), "S" (b), "d" (c)
                     : "rcx", "r11", "memory");
    return (int)result;
}

// Stara droga, przez bramę przerwania 0x80. Te same rejestry, ten sam wynik - tylko wolniej.
static inline int syscall_int80(long number, long a, long b, long c) {
    long result;
    __asm__ volatile("int $0x80"
                     : "=a" (result)
                     : "a" (number), "D" (a), "S" (b), "d" (c)
                     : "memory");
    return (int)result;
}

static inline void ae_log(const char* text)   { syscall(SYS_LOG, (long)text, 0, 0); }
static inline void ae_sleep(int ticks)        { syscall(SYS_SLEEP, ticks, 0, 0); }
static inline int  ae_look(int dx, int dy)    { return syscall(SYS_LOOK, dx, dy, 0); }
static inline int  ae_move(int direction)     { return syscall(SYS_MOVE, direction, 0, 0); }
static inline int  ae_build(void)             { return syscall(SYS_BUILD, 0, 0, 0); }
static inline void ae_where(int* x, int* y)   { syscall(SYS_WHERE, (long)x, (long)y, 0); }
static inline unsigned int ae_ticks(void)     { return (unsigned int)syscall(SYS_TICKS, 0, 0, 0); }
static inline void ae_exit(int code)          { syscall(SYS_EXIT, code, 0, 0); while (1) { } }
static inline int  ae_spawn(const char* name) { return syscall(SYS_SPAWN, (long)name, 0, 0); }
static inline int  ae_wait(int pid)           { return syscall(SYS_WAIT, pid, 0, 0); }
static inline void ae_announce(const char* t) { syscall(SYS_ANNOUNCE, (long)t, 0, 0); }

// Pliki: deskryptor to mała liczba, którą jądro oddaje przy otwarciu; -1 oznacza porażkę
static inline int  ae_open(const char* path, int flags)             { return syscall(SYS_OPEN, (long)path, flags, 0); }
static inline int  ae_read(int fd, void* buffer, int size)          { return syscall(SYS_READ, fd, (long)buffer, size); }
static inline int  ae_write(int fd, const void* buffer, int size)   { return syscall(SYS_WRITE, fd, (long)buffer, size); }
static inline void ae_close(int fd)                                 { syscall(SYS_CLOSE, fd, 0, 0); }
// Sieć: połączenia TCP. Adres składa ae_ip(10, 0, 2, 2).
#define ae_ip(a, b, c, d) ((int)(((unsigned int)(a) << 24) | ((unsigned int)(b) << 16) | ((unsigned int)(c) << 8) | (unsigned int)(d)))
static inline int  ae_connect(int ip, int port)                        { return syscall(SYS_CONNECT, ip, port, 0); }
static inline int  ae_listen(int port)                                 { return syscall(SYS_LISTEN, port, 0, 0); }
static inline int  ae_accept(int listener)                             { return syscall(SYS_ACCEPT, listener, 0, 0); }
static inline int  ae_send(int socket, const void* buffer, int size)   { return syscall(SYS_SEND, socket, (long)buffer, size); }
static inline int  ae_recv(int socket, void* buffer, int size)         { return syscall(SYS_RECV, socket, (long)buffer, size); }
static inline void ae_shut(int socket)                                 { syscall(SYS_SHUT, socket, 0, 0); }
static inline int  ae_readdir(const char* path, int index, DirEntry* entry) { return syscall(SYS_READDIR, (long)path, index, (long)entry); }

// Notatnik: strona pamięci, którą jądro daje każdemu programowi pod tym samym adresem
#define AE_NOTEBOOK ((volatile unsigned int*)0x00800000)

// ---------------------------------------------------------------------
// CZĘŚĆ 2: BIBLIOTEKA (pliki user/lib/*.c)
// Te funkcje nie potrzebują jądra - to zwykły kod, tyle że wspólny dla wszystkich programów.
// ---------------------------------------------------------------------

// Napisy i pamięć
int   ae_strlen(const char* text);
void  ae_memset(void* destination, int value, unsigned int size);

// Formatowanie jak w printf: %d %u %x %s %c %%
int   ae_snprintf(char* buffer, int size, const char* format, ...);
void  ae_printf(const char* format, ...);       // Formatuje i wysyła do dziennika jądra (SYS_LOG)
void  ae_fprintf(int fd, const char* format, ...);      // Formatuje i zapisuje do otwartego pliku

// Liczby pseudolosowe (ziarno ustawia się samo przy pierwszym użyciu - z zegara systemu)
unsigned int ae_random(void);
int   ae_random_below(int limit);               // Liczba z zakresu 0 .. limit-1

// Pomocnicy do chodzenia po mapie
extern const int ae_step_x[4];                  // O ile zmienia się x przy ruchu w kierunku 0-3
extern const int ae_step_y[4];                  // O ile zmienia się y
int   ae_can_enter(int direction);              // Czy pole w tym kierunku nadaje się do wejścia?
int   ae_abs(int value);

#endif
