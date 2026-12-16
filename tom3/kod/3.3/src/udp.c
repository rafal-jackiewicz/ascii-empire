// --- PLIK: src/udp.c ---
// Koperty Ethernet / IPv4 / UDP

#include "pcnet.h"
#include "udp.h"
#include "vmm.h"
#include "game.h"

// =====================================================================
// MIĘDZYNARODOWA POCZTA (Koperty Ethernet -> IPv4 -> UDP -> Dane gry)
// =====================================================================

// ZŁOTE FUNKCJE SIECIOWE (Odwracanie bajtów dla Internetu)
// Odwraca 16-bitową liczbę (np. porty sieciowe)
unsigned short htons(unsigned short hostshort) {
    return (unsigned short)((hostshort >> 8) | (hostshort << 8));
}

// Odwraca 32-bitową liczbę (np. adresy IP)
unsigned int htonl(unsigned int hostlong) {
    return ((hostlong & 0x000000FF) << 24) |
           ((hostlong & 0x0000FF00) << 8) |
           ((hostlong & 0x00FF0000) >> 8) |
           ((hostlong & 0xFF000000) >> 24);
}

// Funkcja wyliczająca Sumę Kontrolną (Checksum) nagłówka IP - absolutnie wymagana przez internet!
// Zapobiega przetwarzaniu uszkodzonych pakietów.
unsigned short calculate_checksum(unsigned char *data, int nbytes) {
    unsigned int sum = 0;

    // Sumujemy wszystkie 16-bitowe słowa (bajt po bajcie, żeby nie martwić się o wyrównanie)
    while (nbytes > 1) {
        sum += (unsigned int)(data[0] | (data[1] << 8));
        data += 2;
        nbytes -= 2;
    }
    // Jeśli został 1 nieparzysty bajt
    if (nbytes == 1) {
        sum += data[0];
    }

    // Zawijamy nadmiar (przeniesienia ponad 16 bitów) i negujemy bity
    sum = (sum >> 16) + (sum & 0xFFFF);
    sum += (sum >> 16);
    return (unsigned short)~sum;
}

// STRUKTURY KOPERT INTERNETOWYCH (Bezwzględny format!)

// Koperta 1: KARTA SIECIOWA (MAC) - 14 bajtów
typedef struct {
    unsigned char dest_mac[6]; // Adres MAC rutera lub sąsiada
    unsigned char src_mac[6];  // Nasz MAC (wirtualnej maszyny)
    unsigned short ethertype;  // Typ: 0x0800 dla Internet Protocol (IPv4)
} __attribute__((packed)) EthernetHeader;

// Koperta 2: INTERNET (IPv4) - 20 bajtów
typedef struct {
    unsigned char version_ihl;     // Wersja IP (4) oraz długość nagłówka
    unsigned char tos;             // Typ usługi (zazwyczaj 0)
    unsigned short total_length;   // Długość całego pakietu (IP + UDP + Dane)
    unsigned short identification; // Unikalne ID pakietu
    unsigned short flags_frag;     // Flagi fragmentacji (np. 0x4000 = nie fragmentuj)
    unsigned char ttl;             // Time To Live (ile ruterów pakiet może minąć, np. 64)
    unsigned char protocol;        // Protokół ukryty w środku (17 = UDP)
    unsigned short checksum;       // Suma kontrolna tego nagłówka
    unsigned int src_ip;           // Nasz adres IP (np. 192.168.1.10)
    unsigned int dest_ip;          // Adres IP odbiorcy
} __attribute__((packed)) IPv4Header;

// Koperta 3: TRANSPORT (UDP) - 8 bajtów
typedef struct {
    unsigned short src_port;       // Nasz port wyjściowy (np. 12345)
    unsigned short dest_port;      // Port gry u sąsiada (np. 12345)
    unsigned short length;         // Długość: UDPHeader + Dane
    unsigned short checksum;       // Suma kontrolna UDP (0 = wyłączona, co IPv4 dopuszcza)
} __attribute__((packed)) UDPHeader;

// NASZA ZŁOTA PACZKA - Czyste dane gry! (12 bajtów)
typedef struct {
    char message[8];               // Np. "GOLD"
    int amount;                    // Np. 50 (Nasze złoto z ASCII Empire)
} __attribute__((packed)) GamePayload;

// STRUKTURA GŁÓWNA - Wielkie Pudło, które wręczamy karcie sieciowej.
// 14 + 20 + 8 + 12 = 54 bajty, a najkrótsza legalna ramka Ethernet ma 60 bajtów
// (bez 4-bajtowej sumy kontrolnej, którą dopisuje karta), dlatego dokładamy 6 bajtów wypełnienia.
typedef struct {
    EthernetHeader eth;
    IPv4Header ip;
    UDPHeader udp;
    GamePayload payload;
    unsigned char padding[6];
} __attribute__((packed)) FullNetworkPacket;

#define GAME_PORT 12345

// Nasz globalny bufor nadawczy (koszyk Tx z Rozdziału 9 wskazuje właśnie na niego)
FullNetworkPacket tx_packet;
unsigned short ip_packet_id = 1;   // Kolejny numer wysyłanego pakietu

// SILNIK WYSYŁAJĄCY PAKIETY W ŚWIAT
// Funkcja konstruująca i wystrzeliwująca pakiet przez kartę sieciową
void send_internet_trade_offer(unsigned int target_ip) {
    // Jeśli poprzedni gołąb jeszcze nie odleciał (koszyk wciąż należy do karty), rezygnujemy
    if (tx_desc.status & 0x80000000) return;

    // 1. Zdejmujemy złoto ze skarbca Wodza
    gold_add(-50);

    // 2. Wypełniamy DANE GRY (Środek cebuli)
    for (int i = 0; i < 8; i++) tx_packet.payload.message[i] = 0;
    tx_packet.payload.message[0] = 'G';
    tx_packet.payload.message[1] = 'O';
    tx_packet.payload.message[2] = 'L';
    tx_packet.payload.message[3] = 'D';
    tx_packet.payload.amount = 50;
    for (int i = 0; i < 6; i++) tx_packet.padding[i] = 0;

    // 3. Wypełniamy nagłówek UDP (Warstwa Transportowa)
    tx_packet.udp.src_port = htons(GAME_PORT);  // Port naszej gry
    tx_packet.udp.dest_port = htons(GAME_PORT); // Port gry celu
    tx_packet.udp.length = htons(sizeof(UDPHeader) + sizeof(GamePayload));
    tx_packet.udp.checksum = 0;                 // 0 oznacza wyłączoną sumę kontrolną dla UDP

    // 4. Wypełniamy nagłówek IPv4 (Warstwa Internetu)
    // 0x45 to scalone dwie liczby: Wersja 4 (IPv4) i Długość Nagłówka 5 (5 * 32 bity = 20 bajtów)
    tx_packet.ip.version_ihl = 0x45;
    tx_packet.ip.tos = 0;
    tx_packet.ip.total_length = htons(sizeof(IPv4Header) + sizeof(UDPHeader) + sizeof(GamePayload));
    tx_packet.ip.identification = htons(ip_packet_id++);
    tx_packet.ip.flags_frag = htons(0x4000); // 0x4000 = Don't Fragment
    tx_packet.ip.ttl = 64;                   // Przeżyje maksymalnie 64 "przeskoki" ruterów
    tx_packet.ip.protocol = 17;              // Kod protokołu UDP

    // Adresy IP: nasz jest zakodowany na sztywno (192.168.1.10).
    // W hex to: 192=C0, 168=A8, 1=01, 10=0A -> 0xC0A8010A
    unsigned int my_ip = 0xC0A8010A;
    tx_packet.ip.src_ip = htonl(my_ip);
    tx_packet.ip.dest_ip = htonl(target_ip);

    // Zanim wyślemy, musimy wyliczyć sumę kontrolną samego nagłówka IP (wymóg ruterów!)
    tx_packet.ip.checksum = 0; // Zerujemy przed obliczeniem
    tx_packet.ip.checksum = calculate_checksum((unsigned char*)&tx_packet.ip, sizeof(IPv4Header));

    // 5. Wypełniamy nagłówek Ethernet (Warstwa Łącza)
    // Nie mamy protokołu ARP, więc nie znamy adresu MAC sąsiada - nadajemy do wszystkich (Broadcast)
    for (int i = 0; i < 6; i++) {
        tx_packet.eth.dest_mac[i] = 0xFF;
        tx_packet.eth.src_mac[i] = my_mac[i];      // Nasz własny adres MAC
    }
    // Wskazujemy warstwie Ethernetowej, że w środku znajduje się pakiet IPv4
    tx_packet.eth.ethertype = htons(0x0800);

    // 6. ODDANIE ZLECENIA KARCIE PCNET (Technologia DMA z Rozdziału 9)
    // Flagi: Własność karty (OWN) | Początek Pakietu (STP) | Koniec Pakietu (ENP) + rozmiar paczki
    tx_desc.address = V2P(&tx_packet);     // Karta dostaje adres fizyczny paczki
    tx_desc.status = pcnet_desc_status(sizeof(FullNetworkPacket), 0x03000000);

    // Uderzamy w dzwonek na Poczcie Głównej (bit TDMD), każąc karcie rozpocząć wysyłanie!
    pcnet_write_csr(0, 0x0008);
}

// ODBIÓR: czy w koszyku Rx leży paczka ze złotem dla naszej gry?
// Zwraca ilość złota z paczki albo 0, jeśli to nie nasz pakiet.
int receive_internet_trade_offer() {
    FullNetworkPacket* packet = (FullNetworkPacket*)rx_buffer;

    if (packet->eth.ethertype != htons(0x0800)) return 0;   // To nie IPv4
    if (packet->ip.version_ihl != 0x45) return 0;           // Nietypowy nagłówek IP
    if (packet->ip.protocol != 17) return 0;                // To nie UDP
    if (packet->udp.dest_port != htons(GAME_PORT)) return 0; // To nie port naszej gry
    if (packet->payload.message[0] != 'G' || packet->payload.message[1] != 'O' ||
        packet->payload.message[2] != 'L' || packet->payload.message[3] != 'D') return 0;

    // Nie ufamy ślepo danym z sieci: przyjmujemy tylko rozsądne kwoty
    if (packet->payload.amount <= 0 || packet->payload.amount > 1000) return 0;
    return packet->payload.amount;
}
