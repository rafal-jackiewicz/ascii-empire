// --- PLIK: user/ae.h ---
// Wszystko, co program użytkownika potrafi powiedzieć jądru.
// Każda z tych funkcji to trzy rzeczy: argumenty do rejestrów, rozkaz "int 0x80", wynik z EAX.
#ifndef AE_H_INCLUDED
#define AE_H_INCLUDED

#include "sysnum.h"

// Wywołanie systemowe z (najwyżej) trzema argumentami.
// Umowa: numer usługi w EAX, argumenty w EBX, ECX, EDX; wynik wraca w EAX.
static inline int syscall(int number, int a, int b, int c) {
    int result;
    __asm__ volatile("int $0x80"
                     : "=a" (result)
                     : "a" (number), "b" (a), "c" (b), "d" (c)
                     : "memory");
    return result;
}

static inline void ae_log(const char* text)   { syscall(SYS_LOG, (int)text, 0, 0); }
static inline void ae_sleep(int ticks)        { syscall(SYS_SLEEP, ticks, 0, 0); }
static inline int  ae_look(int dx, int dy)    { return syscall(SYS_LOOK, dx, dy, 0); }
static inline int  ae_move(int direction)     { return syscall(SYS_MOVE, direction, 0, 0); }
static inline int  ae_build(void)             { return syscall(SYS_BUILD, 0, 0, 0); }
static inline void ae_where(int* x, int* y)   { syscall(SYS_WHERE, (int)x, (int)y, 0); }
static inline unsigned int ae_ticks(void)     { return (unsigned int)syscall(SYS_TICKS, 0, 0, 0); }

// Notatnik: strona pamięci, którą jądro daje każdemu programowi pod tym samym adresem
#define AE_NOTEBOOK ((volatile unsigned int*)0x00800000)

#endif
