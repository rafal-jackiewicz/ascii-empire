// --- PLIK: src/tcp_services.c ---
// Dwa małe programy pokazowe na TCP: serwer echa (port 7) i rozkaz "polacz"

#include "tcp.h"
#include "task.h"
#include "timer.h"
#include "kprintf.h"

// Z bajtów z sieci robimy bezpieczny napis do dziennika: tylko znaki drukowalne, koniec na znaku nowej linii
static void printable(const unsigned char* data, int length, char* text, int size) {
    int k = 0;
    for (int i = 0; i < length && k < size - 1; i++) {
        if (data[i] == '\n' || data[i] == '\r') break;
        text[k++] = (data[i] >= 32 && data[i] < 127) ? (char)data[i] : '?';
    }
    text[k] = 0;
}

// SERWER ECHA: co przyjdzie, odsyła. Każde połączenie obsługuje osobny wątek, żeby jeden
// powolny rozmówca nie blokował pozostałych.
static void echo_session(void* arg) {
    TcpConnection* connection = (TcpConnection*)arg;
    unsigned char data[512];
    char text[16], line[64];
    unsigned int total = 0;
    kprintf("[%u] Echo: połączenie od %s:%u\n", global_ticks, ip_text(tcp_remote_ip(connection), text), tcp_remote_port(connection));
    for (;;) {
        int count = tcp_receive(connection, data, sizeof(data), 0);
        if (count <= 0) {
            kprintf("[%u] Echo: %s; odesłano %u bajtów\n", global_ticks, count == 0 ? "rozmówca skończył" : "połączenie zerwane", total);
            break;
        }
        if (total == 0) { printable(data, count, line, sizeof(line)); kprintf("[%u] Echo: pierwsza linia: \"%s\"\n", global_ticks, line); }
        if (tcp_send(connection, data, count) < 0) break;
        total += (unsigned int)count;
    }
    tcp_close(connection);
}

static void echo_server(void* arg) {
    (void)arg;
    TcpConnection* listener = tcp_listen(7);
    if (listener == 0) return;
    for (;;) {
        TcpConnection* connection = tcp_accept(listener);
        if (task_create("echo", echo_session, connection) == 0) tcp_close(connection);
    }
}

// ROZKAZ "polacz adres port": łączymy się, wysyłamy powitanie, wypisujemy odpowiedź, zamykamy.
static unsigned int demo_ip;
static unsigned short demo_port;
static volatile int demo_busy = 0;

static void demo_thread(void* arg) {
    (void)arg;
    char text[16], line[96];
    unsigned char data[256];
    kprintf("[%u] TCP: łączę się z %s:%u\n", global_ticks, ip_text(demo_ip, text), demo_port);
    TcpConnection* connection = tcp_connect(demo_ip, demo_port, 500);
    if (connection == 0) {
        kprintf("[%u] TCP: połączenie z %s:%u nieudane (odmowa albo brak odpowiedzi)\n", global_ticks, text, demo_port);
        demo_busy = 0;
        return;
    }
    kprintf("[%u] TCP: połączono z %s:%u\n", global_ticks, text, demo_port);
    const char* hello = "Pozdrowienia z ASCII Empire!\n";
    int length = 0;
    while (hello[length] != 0) length++;
    tcp_send(connection, hello, length);
    for (;;) {
        int count = tcp_receive(connection, data, sizeof(data), 300);  // Czekamy na odpowiedź najwyżej 3 sekundy
        if (count <= 0) {
            kprintf("[%u] TCP: %s\n", global_ticks, count == 0 ? "druga strona zamknęła połączenie" : count == -2 ? "cisza od 3 sekund - kończę" : "połączenie zerwane");
            break;
        }
        printable(data, count, line, sizeof(line));
        kprintf("[%u] TCP: odebrano %d bajtów: \"%s\"\n", global_ticks, count, line);
    }
    tcp_close(connection);
    kprintf("[%u] TCP: rozłączono z %s:%u\n", global_ticks, text, demo_port);
    demo_busy = 0;
}

void tcp_demo_connect(unsigned int ip, unsigned short port) {
    if (demo_busy) { kprintf("[%u] TCP: poprzednie połączenie próbne jeszcze trwa\n", global_ticks); return; }
    demo_busy = 1;
    demo_ip = ip; demo_port = port;
    task_create("polacz", demo_thread, 0);
}

void tcp_services_init(void) {
    task_create("serwer echa", echo_server, 0);
}
