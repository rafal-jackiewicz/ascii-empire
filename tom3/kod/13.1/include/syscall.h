// --- PLIK: include/syscall.h ---
// Okienko Podawcze: obsługa wywołań systemowych po stronie jądra
#ifndef SYSCALL_H_INCLUDED
#define SYSCALL_H_INCLUDED

#include "sysnum.h"

#include "types.h"

// Stan procesora zapisany przez łapacz isr128 (ten sam układ co przy wyjątkach,
// tylko bez numeru wyjątku i kodu błędu). Kolejność pól = odwrotna kolejność makra PUSH_ALL.
//
// UMOWA WYWOŁAŃ SYSTEMOWYCH (od rozdziału 10.2): numer usługi w RAX, argumenty w RDI, RSI, RDX,
// wynik w RAX. To te same rejestry, w których funkcje w C przekazują sobie trzy pierwsze argumenty.
typedef struct {
    u64 r15, r14, r13, r12, r11, r10, r9, r8;
    u64 rdi, rsi, rbp, rbx, rdx, rcx, rax;
    u64 rip, cs, rflags, user_rsp, user_ss;         // Odkłada procesor
} SyscallFrame;

void syscall_init();                            // Wpisuje bramę 0x80 do IDT i przygotowuje rozkaz syscall na procesorze startowym
void syscall_init_cpu(int cpu);                 // Ustawia rejestry MSR rozkazu syscall na procesorze, który to woła
void syscall_set_kernel_stack(int cpu, uptr stack_top);     // Stos jądra dla wejść rozkazem syscall (woła planista)
void syscall_handler_c(SyscallFrame* frame);    // Woła ją łapacz isr128

#endif
