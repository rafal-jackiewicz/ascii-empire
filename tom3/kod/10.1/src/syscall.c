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
    set_idt_gate_user(0x80, (unsigned int)isr128);
}

// Zamienia deskryptor programu (0-7) na deskryptor VFS. Program zna tylko SWOJE numery:
// nie może podać numeru cudzego pliku, bo sprawdzamy go w jego własnej tablicy.
static int process_file(Process* process, unsigned int fd) {
    if (fd >= PROCESS_MAX_FILES) return -1;
    return process->files[fd];
}

// Czytanie i pisanie plików idzie przez bufor pośredni w jądrze, porcjami po 256 bajtów:
// VFS nigdy nie dostaje do ręki adresu użytkownika, a każda porcja przechodzi przez kontrolę.
static int file_read(Process* process, unsigned int fd, unsigned int user_buffer, unsigned int size) {
    int file = process_file(process, fd);
    if (file < 0) return -1;
    char chunk[256];
    unsigned int total = 0;
    while (total < size) {
        unsigned int part = size - total < sizeof(chunk) ? size - total : sizeof(chunk);
        int got = vfs_read(file, chunk, part);
        if (got <= 0) break;
        if (!copy_to_user((void*)(user_buffer + total), chunk, got)) {
            process_kill_current("podał jądru zły bufor do odczytu pliku (0x%08x)", user_buffer);
        }
        total += got;
        if ((unsigned int)got < part) break;
    }
    return (int)total;
}

static int file_write(Process* process, unsigned int fd, unsigned int user_buffer, unsigned int size) {
    int file = process_file(process, fd);
    if (file < 0) return -1;
    char chunk[256];
    unsigned int total = 0;
    while (total < size) {
        unsigned int part = size - total < sizeof(chunk) ? size - total : sizeof(chunk);
        if (!copy_from_user(chunk, (const void*)(user_buffer + total), part)) {
            process_kill_current("podał jądru zły bufor do zapisu pliku (0x%08x)", user_buffer);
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
            char name[64];           // Nazwa albo pełna ścieżka pliku z programem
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

        case SYS_OPEN: {
            char path[64];
            if (!copy_string_from_user(path, (const char*)frame->ebx, sizeof(path))) {
                process_kill_current("podał jądru zły adres ścieżki (0x%08x)", frame->ebx);
            }
            // Szukamy wolnego miejsca w tablicy deskryptorów TEGO programu
            int slot = -1;
            for (int i = 0; i < PROCESS_MAX_FILES; i++) {
                if (process->files[i] < 0) { slot = i; break; }
            }
            if (slot >= 0) {
                int file = vfs_open(path, (int)frame->ecx);
                if (file >= 0) {
                    process->files[slot] = file;
                    result = slot;
                }
            }
            break;
        }

        case SYS_READ:
            result = file_read(process, frame->ebx, frame->ecx, frame->edx);
            break;

        case SYS_WRITE:
            result = file_write(process, frame->ebx, frame->ecx, frame->edx);
            break;

        case SYS_CLOSE: {
            int file = process_file(process, frame->ebx);
            if (file >= 0) {
                vfs_close(file);
                process->files[frame->ebx] = -1;
                result = 0;
            }
            break;
        }

        case SYS_READDIR: {
            char path[64];
            DirEntry entry;
            if (!copy_string_from_user(path, (const char*)frame->ebx, sizeof(path))) {
                process_kill_current("podał jądru zły adres ścieżki (0x%08x)", frame->ebx);
            }
            result = vfs_readdir(path, (int)frame->ecx, &entry);
            if (result && !copy_to_user((void*)frame->edx, &entry, sizeof(entry))) {
                process_kill_current("podał jądru adres 0x%08x, który do niego nie należy", frame->edx);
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
            if (frame->eax == SYS_CONNECT) {
                if (frame->ecx == 0 || frame->ecx > 65535) break;
                connection = tcp_connect(frame->ebx, (unsigned short)frame->ecx, 500);
            } else {
                // Porty poniżej 1024 są "uprzywilejowane": tradycyjnie zajmują je usługi systemu.
                if (frame->ebx < 1024 || frame->ebx > 65535) break;
                connection = tcp_listen((unsigned short)frame->ebx);
            }
            if (connection != 0) { process->sockets[slot] = connection; result = slot; }
            break;
        }

        case SYS_ACCEPT: {
            TcpConnection* listener = socket_of(process, frame->ebx);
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
            TcpConnection* connection = socket_of(process, frame->ebx);
            if (connection == 0 || (int)frame->edx < 0) break;
            unsigned char chunk[256];
            unsigned int total = 0;
            result = 0;
            while (total < frame->edx) {
                unsigned int part = frame->edx - total < sizeof(chunk) ? frame->edx - total : sizeof(chunk);
                if (!copy_from_user(chunk, (const void*)(frame->ecx + total), part)) {
                    process_kill_current("podał jądru zły adres bufora do wysłania (0x%08x)", frame->ecx);
                }
                int sent = tcp_send(connection, chunk, (int)part);
                if (sent < 0) { if (total == 0) result = NET_ERROR; break; }
                total += (unsigned int)sent;
                result = (int)total;
            }
            break;
        }

        case SYS_RECV: {
            TcpConnection* connection = socket_of(process, frame->ebx);
            if (connection == 0 || (int)frame->edx <= 0) break;
            unsigned char chunk[256];
            int capacity = frame->edx < sizeof(chunk) ? (int)frame->edx : (int)sizeof(chunk);
            // Adres badamy PRZED czekaniem: program ze złym buforem ma zginąć od razu, a nie dopiero wtedy, gdy nadejdą dane
            if (!user_range_ok(frame->ecx, (unsigned int)capacity, 1)) {
                process_kill_current("podał jądru zły adres bufora na odebrane dane (0x%08x)", frame->ecx);
            }
            int count = tcp_receive(connection, chunk, capacity, 500);
            if (count > 0 && !copy_to_user((void*)frame->ecx, chunk, (unsigned int)count)) {
                process_kill_current("podał jądru zły adres bufora na odebrane dane (0x%08x)", frame->ecx);
            }
            result = count;
            break;
        }

        case SYS_SHUT: {
            TcpConnection* connection = socket_of(process, frame->ebx);
            if (connection == 0) break;
            tcp_close(connection);
            process->sockets[frame->ebx] = 0;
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
