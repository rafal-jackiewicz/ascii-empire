// --- PLIK: include/syscall.h ---
// Okienko Podawcze: obsługa wywołań systemowych po stronie jądra
#ifndef SYSCALL_H_INCLUDED
#define SYSCALL_H_INCLUDED

#include "sysnum.h"

// Stan procesora zapisany przez łapacz isr128 (ten sam układ co przy wyjątkach,
// tylko bez numeru wyjątku i kodu błędu)
typedef struct {
    unsigned int es, ds;
    unsigned int edi, esi, ebp, esp_before_pusha, ebx, edx, ecx, eax;
    unsigned int eip, cs, eflags, user_esp, user_ss;
} SyscallFrame;

void syscall_init();                            // Wpisuje bramę 0x80 do IDT
void syscall_handler_c(SyscallFrame* frame);    // Woła ją łapacz isr128

#endif
