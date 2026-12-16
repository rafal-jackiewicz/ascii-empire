// --- PLIK: src/syscall.c ---
// Okienko Podawcze: jedyne drzwi, którymi program użytkownika może wejść do jądra.
// Program wkłada numer usługi do EAX, argumenty do EBX, ECX, EDX i wykonuje "int 0x80".
// Procesor przechodzi do pierścienia 0, a my lądujemy tutaj.

#include "tcp.h"
#include "kprintf.h"
#include "timer.h"
#include "idt.h"
#include "task.h"
#include "process.h"
#include "uaccess.h"
#include "monitor.h"
#include "vfs.h"
#include "syscall.h"

extern void isr128();       // Łapacz z interrupts.asm

// Numer gniazda od programu -> połączenie. Zły numer albo puste miejsce dają zero.
static TcpConnection* socket_of(Process* process, unsigned int number) {
    if (number >= PROCESS_MAX_SOCKETS) return 0;
    return (TcpConnection*)process->sockets[number];
}

void syscall_init() {
    // Brama o numerze 0x80 jest JEDYNĄ, którą wolno otworzyć z pierścienia 3
    set_idt_gate_user(0x80, (uptr)isr128);
}

// Zamienia deskryptor programu (0-7) na deskryptor VFS. Program zna tylko SWOJE numery:
// nie może podać numeru cudzego pliku, bo sprawdzamy go w jego własnej tablicy.
static int process_file(Process* process, unsigned int fd) {
    if (fd >= PROCESS_MAX_FILES) return -1;
    return process->files[fd];
}

// Czytanie i pisanie plików idzie przez bufor pośredni w jądrze, porcjami po 256 bajtów:
// VFS nigdy nie dostaje do ręki adresu użytkownika, a każda porcja przechodzi przez kontrolę.
static int file_read(Process* process, unsigned int fd, uptr user_buffer, unsigned int size) {
    int file = process_file(process, fd);
    if (file < 0) return -1;
    char chunk[256];
    unsigned int total = 0;
    while (total < size) {
        unsigned int part = size - total < sizeof(chunk) ? size - total : sizeof(chunk);
        int got = vfs_read(file, chunk, part);
        if (got <= 0) break;
        if (!copy_to_user((void*)(user_buffer + total), chunk, got)) {
            process_kill_current("podał jądru zły bufor do odczytu pliku (%p)", (void*)user_buffer);
        }
        total += got;
        if ((unsigned int)got < part) break;
    }
    return (int)total;
}

static int file_write(Process* process, unsigned int fd, uptr user_buffer, unsigned int size) {
    int file = process_file(process, fd);
    if (file < 0) return -1;
    char chunk[256];
    unsigned int total = 0;
    while (total < size) {
        unsigned int part = size - total < sizeof(chunk) ? size - total : sizeof(chunk);
        if (!copy_from_user(chunk, (const void*)(user_buffer + total), part)) {
            process_kill_current("podał jądru zły bufor do zapisu pliku (%p)", (void*)user_buffer);
        }
        int put = vfs_write(file, chunk, part);
        if (put <= 0) break;
        total += put;
        if ((unsigned int)put < part) break;
    }
    return (int)total;
}

void syscall_handler_c(SyscallFrame* frame) {
    Process* process = process_current();
    if (process == 0) return;               // int 0x80 wykonane przez wątek jądra - ignorujemy
    process->syscalls++;

    int result = -1;
    switch (frame->rax) {
        case SYS_LOG: {
            // Napis kopiujemy do własnego bufora, sprawdzając po drodze każdą stronę.
            // Dopiero kopii - której program nie może już podmienić - używamy dalej.
            char text[160];
            if (!copy_string_from_user(text, (const char*)frame->rdi, sizeof(text))) {
                process_kill_current("podał jądru zły adres napisu (%p)", (void*)frame->rdi);
            }
            kprintf("[%u] %s nr %u: %s\n", global_ticks, process->name, process->pid, text);
            result = 0;
            break;
        }

        case SYS_SLEEP:
            task_sleep(frame->rdi);
            result = 0;
            break;

        case SYS_LOOK:
            result = process_look(process, (int)frame->rdi, (int)frame->rsi);
            break;

        case SYS_MOVE:
            result = process_move(process, (int)frame->rdi);
            break;

        case SYS_BUILD:
            result = process_build(process);
            break;

        case SYS_WHERE: {
            // Pod adresy od programu piszemy wyłącznie przez copy_to_user. Jeśli któryś
            // nie należy do programu - koniec rozmowy.
            int x = process->x, y = process->y;
            if (!copy_to_user((void*)frame->rdi, &x, sizeof(x))) {
                process_kill_current("podał jądru adres %p, który do niego nie należy", (void*)frame->rdi);
            }
            if (!copy_to_user((void*)frame->rsi, &y, sizeof(y))) {
                process_kill_current("podał jądru adres %p, który do niego nie należy", (void*)frame->rsi);
            }
            result = 0;
            break;
        }

        case SYS_TICKS:
            result = (int)global_ticks;
            break;

        case SYS_EXIT:
            process_exit_current((int)frame->rdi);      // Z tej funkcji się nie wraca
            break;

        case SYS_SPAWN: {
            // Nazwa programu to też napis od użytkownika - kopiujemy ją z kontrolą
            char name[64];           // Nazwa albo pełna ścieżka pliku z programem
            if (!copy_string_from_user(name, (const char*)frame->rdi, sizeof(name))) {
                process_kill_current("podał jądru zły adres nazwy programu (%p)", (void*)frame->rdi);
            }
            result = (int)process_spawn(name, process->pid);
            break;
        }

        case SYS_WAIT:
            // Czekać wolno tylko na programy, które samemu się uruchomiło
            result = process_wait(frame->rdi, process->pid);
            break;

        case SYS_ANNOUNCE: {
            char text[100];
            if (!copy_string_from_user(text, (const char*)frame->rdi, sizeof(text))) {
                process_kill_current("podał jądru zły adres napisu (%p)", (void*)frame->rdi);
            }
            game_message("%s", text);
            result = 0;
            break;
        }

        case SYS_OPEN: {
            char path[64];
            if (!copy_string_from_user(path, (const char*)frame->rdi, sizeof(path))) {
                process_kill_current("podał jądru zły adres ścieżki (%p)", (void*)frame->rdi);
            }
            // Szukamy wolnego miejsca w tablicy deskryptorów TEGO programu
            int slot = -1;
            for (int i = 0; i < PROCESS_MAX_FILES; i++) {
                if (process->files[i] < 0) { slot = i; break; }
            }
            if (slot >= 0) {
                int file = vfs_open(path, (int)frame->rsi);
                if (file >= 0) {
                    process->files[slot] = file;
                    result = slot;
                }
            }
            break;
        }

        case SYS_READ:
            result = file_read(process, frame->rdi, frame->rsi, frame->rdx);
            break;

        case SYS_WRITE:
            result = file_write(process, frame->rdi, frame->rsi, frame->rdx);
            break;

        case SYS_CLOSE: {
            int file = process_file(process, frame->rdi);
            if (file >= 0) {
                vfs_close(file);
                process->files[frame->rdi] = -1;
                result = 0;
            }
            break;
        }

        case SYS_READDIR: {
            char path[64];
            DirEntry entry;
            if (!copy_string_from_user(path, (const char*)frame->rdi, sizeof(path))) {
                process_kill_current("podał jądru zły adres ścieżki (%p)", (void*)frame->rdi);
            }
            result = vfs_readdir(path, (int)frame->rsi, &entry);
            if (result && !copy_to_user((void*)frame->rdx, &entry, sizeof(entry))) {
                process_kill_current("podał jądru adres %p, który do niego nie należy", (void*)frame->rdx);
            }
            break;
        }

        // ----- SIEĆ: gniazda. Ten sam porządek co przy plikach: program zna tylko mały numer,
        // jądro trzyma pod nim prawdziwy obiekt i przy każdym użyciu sprawdza, czy numer jest ważny.
        case SYS_CONNECT:
        case SYS_LISTEN: {
            int slot = -1;
            for (int i = 0; i < PROCESS_MAX_SOCKETS; i++) if (process->sockets[i] == 0) { slot = i; break; }
            if (slot < 0) break;
            TcpConnection* connection;
            if (frame->rax == SYS_CONNECT) {
                if (frame->rsi == 0 || frame->rsi > 65535) break;
                connection = tcp_connect(frame->rdi, (unsigned short)frame->rsi, 500);
            } else {
                // Porty poniżej 1024 są "uprzywilejowane": tradycyjnie zajmują je usługi systemu.
                if (frame->rdi < 1024 || frame->rdi > 65535) break;
                connection = tcp_listen((unsigned short)frame->rdi);
            }
            if (connection != 0) { process->sockets[slot] = connection; result = slot; }
            break;
        }

        case SYS_ACCEPT: {
            TcpConnection* listener = socket_of(process, frame->rdi);
            int slot = -1;
            for (int i = 0; i < PROCESS_MAX_SOCKETS; i++) if (process->sockets[i] == 0) { slot = i; break; }
            if (listener == 0 || slot < 0) break;
            TcpConnection* connection = tcp_accept_timeout(listener, 500);
            if (connection == 0) { result = NET_TIMEOUT; break; }
            process->sockets[slot] = connection;
            result = slot;
            break;
        }

        case SYS_SEND: {
            // Dane przenosimy przez bufor jądra, kawałkami: copy_from_user sprawdza każdy adres,
            // a TCP nigdy nie dotyka pamięci programu.
            TcpConnection* connection = socket_of(process, frame->rdi);
            if (connection == 0 || (int)frame->rdx < 0) break;
            unsigned char chunk[256];
            unsigned int total = 0;
            result = 0;
            while (total < frame->rdx) {
                unsigned int part = frame->rdx - total < sizeof(chunk) ? frame->rdx - total : sizeof(chunk);
                if (!copy_from_user(chunk, (const void*)(frame->rsi + total), part)) {
                    process_kill_current("podał jądru zły adres bufora do wysłania (%p)", (void*)frame->rsi);
                }
                int sent = tcp_send(connection, chunk, (int)part);
                if (sent < 0) { if (total == 0) result = NET_ERROR; break; }
                total += (unsigned int)sent;
                result = (int)total;
            }
            break;
        }

        case SYS_RECV: {
            TcpConnection* connection = socket_of(process, frame->rdi);
            if (connection == 0 || (int)frame->rdx <= 0) break;
            unsigned char chunk[256];
            int capacity = frame->rdx < sizeof(chunk) ? (int)frame->rdx : (int)sizeof(chunk);
            // Adres badamy PRZED czekaniem: program ze złym buforem ma zginąć od razu, a nie dopiero wtedy, gdy nadejdą dane
            if (!user_range_ok(frame->rsi, (unsigned int)capacity, 1)) {
                process_kill_current("podał jądru zły adres bufora na odebrane dane (%p)", (void*)frame->rsi);
            }
            int count = tcp_receive(connection, chunk, capacity, 500);
            if (count > 0 && !copy_to_user((void*)frame->rsi, chunk, (unsigned int)count)) {
                process_kill_current("podał jądru zły adres bufora na odebrane dane (%p)", (void*)frame->rsi);
            }
            result = count;
            break;
        }

        case SYS_SHUT: {
            TcpConnection* connection = socket_of(process, frame->rdi);
            if (connection == 0) break;
            tcp_close(connection);
            process->sockets[frame->rdi] = 0;
            result = 0;
            break;
        }

        default:
            process_kill_current("nieznane wywołanie systemowe nr %u", (unsigned int)frame->rax);
            break;
    }

    // Wynik wraca do programu w rejestrze RAX: wpisujemy go do zapisanego stanu,
    // a łapacz odtworzy go makrem POP_ALL
    frame->rax = (u64)(long)result;       // Wynik ujemny (-1) ma zostać ujemny także jako liczba 64-bitowa
}
