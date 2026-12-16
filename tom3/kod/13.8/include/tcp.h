// --- PLIK: include/tcp.h ---
// TCP: z zawodnych pakietów - niezawodny strumień bajtów
#ifndef TCP_H_INCLUDED
#define TCP_H_INCLUDED

#include "ip.h"

#define IP_PROTOCOL_TCP 6
#define TCP_HEADER 20

// Znaczniki w nagłówku (bajt 13)
#define TCP_FIN 0x01        // "Skończyłem nadawać"
#define TCP_SYN 0x02        // "Zaczynamy; oto mój numer początkowy"
#define TCP_RST 0x04        // "Nie ma takiego połączenia" / "zrywam"
#define TCP_PSH 0x08        // "Oddaj te dane programowi od razu"
#define TCP_ACK 0x10        // "Pole potwierdzenia jest ważne"

// Stany połączenia (nazwy z dokumentu RFC 793, żeby łatwo było porównywać z literaturą)
enum {
    TCP_CLOSED = 0, TCP_LISTEN, TCP_SYN_SENT, TCP_SYN_RECEIVED, TCP_ESTABLISHED,
    TCP_FIN_WAIT_1, TCP_FIN_WAIT_2, TCP_CLOSE_WAIT, TCP_CLOSING, TCP_LAST_ACK, TCP_TIME_WAIT
};

typedef struct TcpConnection TcpConnection;

void tcp_init(void);
void tcp_report(void);

// Wszystkie poniższe funkcje wolno wołać tylko ze zwykłego wątku: potrafią czekać.
TcpConnection* tcp_connect(unsigned int ip, unsigned short port, unsigned int timeout_ticks);  // 0 = nie udało się
TcpConnection* tcp_listen(unsigned short port);                 // Zaczyna przyjmować połączenia na porcie
TcpConnection* tcp_accept(TcpConnection* listener);             // Czeka na następne przychodzące połączenie
TcpConnection* tcp_accept_timeout(TcpConnection* listener, unsigned int timeout_ticks);   // To samo, ale najwyżej tyle; 0 = nikt nie przyszedł
int tcp_send(TcpConnection* connection, const void* data, int length);     // Ile bajtów przyjęto; -1 = połączenie zerwane
// Ile bajtów odebrano; 0 = druga strona skończyła nadawać; -1 = zerwane; -2 = minął czas (timeout_ticks, 0 = bez ograniczenia)
int tcp_receive(TcpConnection* connection, void* buffer, int capacity, unsigned int timeout_ticks);
void tcp_close(TcpConnection* connection);                      // "Skończyłem nadawać" i zwolnienie połączenia
void tcp_close_sending(TcpConnection* connection);              // Samo "skończyłem nadawać": odbierać można dalej, strukturę zwolni tcp_close
const char* tcp_state_name(int state);
unsigned int tcp_remote_ip(TcpConnection* connection);
unsigned short tcp_remote_port(TcpConnection* connection);

// Usługi pokazowe
void tcp_services_init(void);                                   // Serwer echa na porcie 7
void tcp_demo_connect(unsigned int ip, unsigned short port);    // Rozkaz "polacz"

#endif
