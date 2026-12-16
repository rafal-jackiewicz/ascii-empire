// --- PLIK: user/goniec.c ---
// Goniec: program użytkownika, który jest KLIENTEM. Łączy się z serwerem na komputerze gospodarza
// (10.0.2.2, port 7700), zdaje krótki raport i wypisuje odpowiedź.

#include "ae.h"

int main(void) {
    int socket = ae_connect(ae_ip(10, 0, 2, 2), 7700);
    if (socket < 0) { ae_printf("Goniec: nikt nie otwiera pod 10.0.2.2:7700\n"); return 1; }
    int x, y;
    ae_where(&x, &y);
    char report[100];
    int length = ae_snprintf(report, sizeof(report), "Raport gońca: stoję na polu (%d, %d), zegar wskazuje %u\n", x, y, ae_ticks());
    ae_send(socket, report, length);

    char answer[100];
    int total = 0, silent = 0;
    for (;;) {                                              // Czytamy, aż serwer zamknie połączenie
        int got = ae_recv(socket, answer + total, (int)sizeof(answer) - 1 - total);
        if (got == NET_TIMEOUT) { if (++silent >= 6) break; continue; }     // Cisza to nie koniec; po pół minucie rezygnujemy
        if (got <= 0) break;
        silent = 0;
        total += got;
        if (total >= (int)sizeof(answer) - 1) break;
    }
    answer[total] = 0;
    for (int i = 0; i < total; i++) if (answer[i] == '\n' || answer[i] == '\r') answer[i] = ' ';
    ae_printf("Goniec: serwer odpowiedział: %s\n", answer);
    ae_shut(socket);
    return 0;
}
