// --- PLIK: include/panic.h ---
#ifndef PANIC_H_INCLUDED
#define PANIC_H_INCLUDED

#include "types.h"

// Stan procesora zapisany na stosie w chwili wyjątku.
// Kolejność pól odpowiada DOKŁADNIE kolejności, w jakiej wartości trafiły na stos
// (patrz exc_common w pliku interrupts.asm) - od ostatnio odłożonej.
typedef struct {
    u64 r15, r14, r13, r12, r11, r10, r9, r8;       // Piętnaście rejestrów: makro PUSH_ALL
    u64 rdi, rsi, rbp, rbx, rdx, rcx, rax;          // (czytane od końca - stos rośnie w dół)
    u64 int_no;                 // Numer wyjątku (odkłada nasz "łapacz")
    u64 err_code;               // Kod błędu (odkłada procesor albo nasz "łapacz" jako 0)
    u64 rip, cs, rflags;        // Odkłada procesor
    u64 rsp, ss;                // W trybie 64-bitowym procesor odkłada je ZAWSZE, nie tylko z pierścienia 3
} ExceptionFrame;

void exceptions_init();                    // Wpisuje 32 wyjątki procesora do IDT
void exception_handler_c(ExceptionFrame* frame);
void panic(const char* message);           // Awaryjne zatrzymanie systemu z komunikatem
void panicf(const char* format, ...) PRINTF_LIKE(1, 2);      // To samo, ale komunikat składamy jak w kprintf

#endif
