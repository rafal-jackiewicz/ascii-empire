// --- PLIK: include/udp.h ---
// UDP: najprostsza poczta Internetu - numer portu nadawcy, numer portu adresata i dane.
// Oraz DHCP: jak komputer, który nic o sieci nie wie, dostaje adres.
#ifndef UDP_H_INCLUDED
#define UDP_H_INCLUDED

#include "ip.h"

#define UDP_HEADER 8

// Odbiorca datagramów przychodzących na dany port. Dostaje same dane (bez nagłówka UDP)
// i odpowiada za zwolnienie bufora.
typedef void (*UdpHandler)(NetBuf* buffer, unsigned int source_ip, unsigned short source_port);

void udp_init(void);
int udp_bind(unsigned short port, UdpHandler handler, const char* name);   // 1 = port zajęty dla nas
void udp_send(NetBuf* buffer, unsigned int destination_ip, unsigned short source_port, unsigned short destination_port);
void udp_send_from(NetBuf* buffer, unsigned int source_ip, unsigned int destination_ip, unsigned short source_port, unsigned short destination_port);
void udp_report(void);

// Początek sumy kontrolnej UDP (i TCP): "pseudonagłówek" - adresy z koperty IP, numer protokołu
// i długość. Dzięki niemu suma wykrywa także datagram, który trafił pod zły adres.
unsigned int transport_sum(unsigned int source_ip, unsigned int destination_ip, unsigned char protocol, int length);

// --- DHCP ---
extern unsigned int net_dns;            // Adres serwera nazw (przyda się w rozdziale 9)
void dhcp_init(int enabled);            // enabled = 0: zostają ustawienia wpisane na sztywno
void dhcp_restart(void);                // Rozkaz "dhcp": zacznij od nowa
void dhcp_stop(void);                   // Rozkaz "adres": ustawienia ręczne, DHCP milknie
void dhcp_report(void);

#endif
