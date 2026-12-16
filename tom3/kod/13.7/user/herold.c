// --- PLIK: user/herold.c ---
// Herold: program użytkownika, który jest SERWEREM. Słucha na porcie 7777 i odpowiada na pytania
// zadawane zwykłym tekstem - z innego komputera, na przykład programem netcat:
//     gdzie      - na którym polu stoi wysłannik tego programu
//     czas       - ile tyknięć zegara minęło od startu systemu
//     echo ...   - odsyła resztę linii
//     bunt       - program celowo sięga pod zły adres (sprawdzian sprzątania po zabitym programie)
//     koniec     - zamyka rozmowę
// Wszystko, co tu widać, działa w pierścieniu 3: do sieci program ma dostęp wyłącznie przez wywołania systemowe.

#include "ae.h"

static int starts_with(const char* text, const char* word) {
    while (*word != 0) if (*text++ != *word++) return 0;
    return 1;
}

static void say(int socket, const char* text) { ae_send(socket, text, ae_strlen(text)); }

// Czyta jedną linię (do znaku nowej linii). Zwraca długość, 0 = pusta linia, -1 = rozmówca odszedł.
static int read_line(int socket, char* line, int size) {
    int length = 0, silent = 0;
    for (;;) {
        char c;
        int got = ae_recv(socket, &c, 1);
        if (got == NET_TIMEOUT) { if (++silent >= 6) return -1; continue; }     // Pół minuty ciszy: żegnamy
        if (got <= 0) return -1;
        silent = 0;
        if (c == '\r') continue;
        if (c == '\n') { line[length] = 0; return length; }
        if (length < size - 1) line[length++] = c;
    }
}

int main(void) {
    int listener = ae_listen(7777);
    if (listener < 0) { ae_printf("Herold: port 7777 jest zajęty\n"); return 1; }
    ae_printf("Herold: słucham na porcie 7777\n");
    int served = 0;
    while (served < 3) {                                    // Trzech petentów i fajrant
        int socket = ae_accept(listener);
        if (socket == NET_TIMEOUT) continue;
        if (socket < 0) break;
        served++;
        ae_printf("Herold: petent nr %d\n", served);
        say(socket, "Herold ASCII Empire. Pytaj: gdzie, czas, echo <tekst>, koniec\n");
        char line[80], answer[120];
        for (;;) {
            int length = read_line(socket, line, sizeof(line));
            if (length < 0 || starts_with(line, "koniec")) break;
            if (starts_with(line, "gdzie")) {
                int x, y;
                ae_where(&x, &y);
                ae_snprintf(answer, sizeof(answer), "Wysłannik herolda stoi na polu (%d, %d)\n", x, y);
            } else if (starts_with(line, "czas")) {
                ae_snprintf(answer, sizeof(answer), "Od startu systemu minęło %u tyknięć zegara\n", ae_ticks());
            } else if (starts_with(line, "echo ")) {
                ae_snprintf(answer, sizeof(answer), "%s\n", line + 5);
            } else if (starts_with(line, "bunt")) {
                say(socket, "Sięgam tam, gdzie mi nie wolno...\n");
                ae_recv(socket, (void*)0xFFFF800000100000ul, 16);     // Adres w pamięci jądra jako bufor: jądro nas zabije
                ae_snprintf(answer, sizeof(answer), "(tej linii nikt nie zobaczy)\n");
            } else {
                ae_snprintf(answer, sizeof(answer), "Nie rozumiem: %s\n", line);
            }
            say(socket, answer);
        }
        say(socket, "Bywaj!\n");
        ae_shut(socket);
    }
    ae_shut(listener);
    ae_printf("Herold: obsłużyłem %d petentów, kończę\n", served);
    return 0;
}
