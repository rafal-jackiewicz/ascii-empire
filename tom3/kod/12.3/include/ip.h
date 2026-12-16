// --- PLIK: include/ip.h ---
// Trzy protokoły, bez których nie ma Internetu: ARP (kto ma ten adres?), IPv4 (koperta z adresem)
// i ICMP (wiadomości służbowe, w tym "ping")
#ifndef IP_H_INCLUDED
#define IP_H_INCLUDED

#include "net.h"

// Adresy IP trzymamy jako zwykłe liczby 32-bitowe w porządku naszego procesora:
// 10.0.2.15 to 0x0A00020F. Na porządek sieciowy zamieniamy je dopiero przy wpisywaniu do nagłówka.
#define IP_ADDRESS(a, b, c, d) (((unsigned int)(a) << 24) | ((unsigned int)(b) << 16) | ((unsigned int)(c) << 8) | (unsigned int)(d))
#define IP_BROADCAST 0xFFFFFFFFu

extern unsigned int net_ip;             // Nasz adres
extern unsigned int net_mask;           // Maska: które bity adresu oznaczają "naszą ulicę"
extern unsigned int net_gateway;        // Brama: sąsiad, który zna drogę do reszty świata

int ip_parse(const char* text, unsigned int* address);  // "10.0.2.2" -> liczba; 1 = poprawny zapis
char* ip_text(unsigned int address, char* buffer);      // Liczba -> "10.0.2.2" (bufor co najmniej 16 znaków)

// Suma kontrolna Internetu: suma 16-bitowych słów z zawijaniem przeniesień, zanegowana.
// Wynik jest gotowy do wpisania w nagłówek funkcją put16.
unsigned short net_checksum(const unsigned char* data, int bytes, unsigned int initial);

// Odczyt i zapis liczb w porządku sieciowym, bajt po bajcie (nie zależy od wyrównania)
static inline unsigned short get16(const unsigned char* p) { return (unsigned short)((p[0] << 8) | p[1]); }
static inline unsigned int get32(const unsigned char* p) { return ((unsigned int)p[0] << 24) | ((unsigned int)p[1] << 16) | ((unsigned int)p[2] << 8) | p[3]; }
static inline void put16(unsigned char* p, unsigned short v) { p[0] = (unsigned char)(v >> 8); p[1] = (unsigned char)v; }
static inline void put32(unsigned char* p, unsigned int v) { p[0] = (unsigned char)(v >> 24); p[1] = (unsigned char)(v >> 16); p[2] = (unsigned char)(v >> 8); p[3] = (unsigned char)v; }

// --- ARP ---
void arp_init(void);
// Wysyła pakiet IP do sąsiada o podanym adresie. Jeśli nie znamy jego adresu MAC, pakiet czeka,
// a w sieć idzie pytanie. Bufor zawsze przechodzi na własność tej funkcji.
void arp_send(NetBuf* buffer, unsigned int neighbour_ip);
void arp_report(void);

// --- IPv4 ---
#define IP_HEADER 20
#define IP_PROTOCOL_ICMP 1
#define IP_PROTOCOL_UDP  17

typedef void (*IpHandler)(NetBuf* buffer, unsigned int source_ip, unsigned int destination_ip);
void ip_init(void);
void ip_register(unsigned char protocol, IpHandler handler, const char* name);
void ip_send(NetBuf* buffer, unsigned int destination_ip, unsigned char protocol);
void ip_send_from(NetBuf* buffer, unsigned int source_ip, unsigned int destination_ip, unsigned char protocol);  // Z jawnym adresem nadawcy
void ip_report(void);

// --- ICMP ---
void icmp_init(void);
void icmp_ping(unsigned int destination_ip);    // Rozkaz "ping": cztery pytania co sekundę
void icmp_report(void);
// Odsyła nadawcy wiadomość "adresat nieosiągalny" (kod 3 = nikt nie słucha na tym porcie). Przejmuje bufor.
void icmp_unreachable(NetBuf* offending, unsigned int source_ip, unsigned char code);

#endif
