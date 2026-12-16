// --- PLIK: src/syscall.c ---
// Okienko Podawcze: jedyne drzwi, którymi program użytkownika może wejść do jądra.
// Program wkłada numer usługi do EAX, argumenty do EBX, ECX, EDX i wykonuje "int 0x80".
// Procesor przechodzi do pierścienia 0, a my lądujemy tutaj.

#include "kprintf.h"
#include "timer.h"
#include "idt.h"
#include "task.h"
#include "process.h"
#include "syscall.h"

extern void isr128();       // Łapacz z interrupts.asm

void syscall_init() {
    // Brama o numerze 0x80 jest JEDYNĄ, którą wolno otworzyć z pierścienia 3
    set_idt_gate_user(0x80, (unsigned int)isr128);
}

void syscall_handler_c(SyscallFrame* frame) {
    Process* process = process_current();
    if (process == 0) return;               // int 0x80 wykonane przez wątek jądra - ignorujemy
    process->syscalls++;

    int result = -1;
    switch (frame->eax) {
        case SYS_LOG:
            // UWAGA: wierzymy programowi na słowo, że EBX wskazuje na napis. To się zemści!
            kprintf("[%u] %s: %s\n", global_ticks, process->name, (const char*)frame->ebx);
            result = 0;
            break;

        case SYS_SLEEP:
            task_sleep(frame->ebx);
            result = 0;
            break;

        case SYS_LOOK:
            result = process_look(process, (int)frame->ebx, (int)frame->ecx);
            break;

        case SYS_MOVE:
            result = process_move(process, (int)frame->ebx);
            break;

        case SYS_BUILD:
            result = process_build(process);
            break;

        case SYS_WHERE:
            // I znów: dwa adresy od programu, pod które jądro posłusznie pisze
            *(int*)frame->ebx = process->x;
            *(int*)frame->ecx = process->y;
            result = 0;
            break;

        case SYS_TICKS:
            result = (int)global_ticks;
            break;

        default:
            kprintf("[%u] %s: nieznane wywołanie systemowe nr %u\n", global_ticks, process->name, frame->eax);
            break;
    }

    // Wynik wraca do programu w rejestrze EAX: wpisujemy go do zapisanego stanu,
    // a łapacz odtworzy go rozkazem popa
    frame->eax = (unsigned int)result;
}
