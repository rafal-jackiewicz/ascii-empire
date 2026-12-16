// --- PLIK: src/syscall.c ---
// Okienko Podawcze: jedyne drzwi, którymi program użytkownika może wejść do jądra.
// Program wkłada numer usługi do EAX, argumenty do EBX, ECX, EDX i wykonuje "int 0x80".
// Procesor przechodzi do pierścienia 0, a my lądujemy tutaj.

#include "kprintf.h"
#include "timer.h"
#include "idt.h"
#include "task.h"
#include "process.h"
#include "uaccess.h"
#include "monitor.h"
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
        case SYS_LOG: {
            // Napis kopiujemy do własnego bufora, sprawdzając po drodze każdą stronę.
            // Dopiero kopii - której program nie może już podmienić - używamy dalej.
            char text[160];
            if (!copy_string_from_user(text, (const char*)frame->ebx, sizeof(text))) {
                process_kill_current("podał jądru zły adres napisu (0x%08x)", frame->ebx);
            }
            kprintf("[%u] %s nr %u: %s\n", global_ticks, process->name, process->pid, text);
            result = 0;
            break;
        }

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

        case SYS_WHERE: {
            // Pod adresy od programu piszemy wyłącznie przez copy_to_user. Jeśli któryś
            // nie należy do programu - koniec rozmowy.
            int x = process->x, y = process->y;
            if (!copy_to_user((void*)frame->ebx, &x, sizeof(x))) {
                process_kill_current("podał jądru adres 0x%08x, który do niego nie należy", frame->ebx);
            }
            if (!copy_to_user((void*)frame->ecx, &y, sizeof(y))) {
                process_kill_current("podał jądru adres 0x%08x, który do niego nie należy", frame->ecx);
            }
            result = 0;
            break;
        }

        case SYS_TICKS:
            result = (int)global_ticks;
            break;

        case SYS_EXIT:
            process_exit_current((int)frame->ebx);      // Z tej funkcji się nie wraca
            break;

        case SYS_SPAWN: {
            // Nazwa programu to też napis od użytkownika - kopiujemy ją z kontrolą
            char name[24];
            if (!copy_string_from_user(name, (const char*)frame->ebx, sizeof(name))) {
                process_kill_current("podał jądru zły adres nazwy programu (0x%08x)", frame->ebx);
            }
            result = (int)process_spawn(name, process->pid);
            break;
        }

        case SYS_WAIT:
            // Czekać wolno tylko na programy, które samemu się uruchomiło
            result = process_wait(frame->ebx, process->pid);
            break;

        case SYS_ANNOUNCE: {
            char text[100];
            if (!copy_string_from_user(text, (const char*)frame->ebx, sizeof(text))) {
                process_kill_current("podał jądru zły adres napisu (0x%08x)", frame->ebx);
            }
            game_message("%s", text);
            result = 0;
            break;
        }

        default:
            process_kill_current("nieznane wywołanie systemowe nr %u", frame->eax);
            break;
    }

    // Wynik wraca do programu w rejestrze EAX: wpisujemy go do zapisanego stanu,
    // a łapacz odtworzy go rozkazem popa
    frame->eax = (unsigned int)result;
}
