// --- PLIK: src/ip.c ---
// IPv4: koperta z adresem nadawcy i adresata, która potrafi przejść przez wiele sieci

#include "ip.h"
#include "sync.h"
#include "timer.h"
#include "kprintf.h"

// Ustawienia "na sztywno" obowiązują, dopóki nie zastąpi ich DHCP (albo na stałe, z parametrem "nodhcp")
unsigned int net_ip      = IP_ADDRESS(10, 0, 2, 15);
unsigned int net_mask    = IP_ADDRESS(255, 255, 255, 0);
unsigned int net_gateway = IP_ADDRESS(10, 0, 2, 2);

static unsigned int packets_in = 0, packets_out = 0, bad_header = 0, bad_checksum = 0, not_for_us = 0, fragments = 0, no_protocol = 0;
static unsigned short next_id = 1;
static Spinlock id_lock = SPINLOCK_INIT;

#define MAX_PROTOCOLS 4
static struct { unsigned char protocol; IpHandler handler; const char* name; unsigned int count; } protocols[MAX_PROTOCOLS];
static int protocol_count = 0;

// "10.0.2.2" -> liczba. Cztery liczby 0-255 rozdzielone kropkami, nic więcej.
int ip_parse(const char* text, unsigned int* address) {
    unsigned int result = 0;
    for (int part = 0; part < 4; part++) {
        if (*text < '0' || *text > '9') return 0;
        unsigned int value = 0;
        int digits = 0;
        while (*text >= '0' && *text <= '9') {
            value = value * 10 + (unsigned int)(*text - '0');
            if (value > 255 || ++digits > 3) return 0;
            text++;
        }
        result = (result << 8) | value;
        if (part < 3) { if (*text != '.') return 0; text++; }
    }
    if (*text != 0 && *text != ' ') return 0;
    *address = result;
    return 1;
}

char* ip_text(unsigned int address, char* buffer) {
    ksnprintf(buffer, 16, "%u.%u.%u.%u", address >> 24, (address >> 16) & 255, (address >> 8) & 255, address & 255);
    return buffer;
}

// SUMA KONTROLNA INTERNETU (RFC 1071). Dodajemy kolejne 16-bitowe słowa; to, co wychodzi poza
// 16 bitów, "zawijamy" - dodajemy z powrotem od dołu. Na koniec negujemy wszystkie bity.
// Odbiorca liczy tę samą sumę RAZEM z polem sumy: poprawny pakiet daje zero.
unsigned short net_checksum(const unsigned char* data, int bytes, unsigned int initial) {
    unsigned int sum = initial;
    for (; bytes > 1; data += 2, bytes -= 2) sum += (unsigned int)((data[0] << 8) | data[1]);
    if (bytes == 1) sum += (unsigned int)(data[0] << 8);        // Nieparzysty ostatni bajt: jakby za nim stało zero
    while (sum >> 16) sum = (sum & 0xFFFF) + (sum >> 16);
    return (unsigned short)~sum;
}

void ip_register(unsigned char protocol, IpHandler handler, const char* name) {
    if (protocol_count == MAX_PROTOCOLS) return;
    protocols[protocol_count].protocol = protocol;
    protocols[protocol_count].handler = handler;
    protocols[protocol_count].name = name;
    protocols[protocol_count].count = 0;
    protocol_count++;
}

// WYSYŁANIE. Nagłówek IPv4 ma 20 bajtów:
//   0     wersja (4) i długość nagłówka w słowach 4-bajtowych (5)      1     rodzaj usługi
//   2-3   długość całego pakietu                                        4-5   numer pakietu
//   6-7   znaczniki i przesunięcie fragmentu                            8     czas życia (TTL)
//   9     protokół w środku (1 = ICMP, 6 = TCP, 17 = UDP)               10-11 suma kontrolna nagłówka
//   12-15 adres nadawcy                                                 16-19 adres adresata
void ip_send_from(NetBuf* buffer, unsigned int source_ip, unsigned int destination_ip, unsigned char protocol) {
    unsigned char* h = netbuf_push(buffer, IP_HEADER);
    if (h == 0) { netbuf_free(buffer); return; }
    spin_lock(&id_lock);
    unsigned short id = next_id++;
    spin_unlock(&id_lock);

    h[0] = 0x45; h[1] = 0;
    put16(h + 2, (unsigned short)buffer->length);
    put16(h + 4, id);
    put16(h + 6, 0x4000);                       // "Nie dziel na fragmenty"
    h[8] = 64;                                  // Pakiet przeżyje najwyżej 64 przejścia przez rutery
    h[9] = protocol;
    put16(h + 10, 0);
    put32(h + 12, source_ip);
    put32(h + 16, destination_ip);
    put16(h + 10, net_checksum(h, IP_HEADER, 0));
    packets_out++;

    // WYBÓR DROGI. Trzy przypadki:
    //   - do wszystkich: ramka rozgłoszeniowa, bez pytania kogokolwiek o adres;
    //   - adresat na naszej ulicy (te same bity pod maską): wprost do niego;
    //   - ktokolwiek inny: do bramy - ona wie, co dalej. Adres IP w kopercie zostaje adresata!
    unsigned int subnet_broadcast = (net_ip & net_mask) | ~net_mask;
    if (destination_ip == IP_BROADCAST || destination_ip == subnet_broadcast) eth_send(buffer, eth_broadcast, ETH_TYPE_IPV4);
    else if ((destination_ip & net_mask) == (net_ip & net_mask)) arp_send(buffer, destination_ip);
    else arp_send(buffer, net_gateway);
}

// Zwykłe wysyłanie: nadawcą jesteśmy my. Osobna funkcja z jawnym adresem nadawcy jest potrzebna jednemu
// protokołowi - DHCP, który pytając o adres musi przedstawić się jako 0.0.0.0.
void ip_send(NetBuf* buffer, unsigned int destination_ip, unsigned char protocol) {
    ip_send_from(buffer, net_ip, destination_ip, protocol);
}

// ODBIÓR. Każde pole sprawdzamy, zanim z niego skorzystamy - to są dane z sieci.
static void ip_input(NetBuf* buffer, const unsigned char* source_mac) {
    (void)source_mac;
    const unsigned char* h = buffer->data;
    packets_in++;
    int header_length = (buffer->length >= IP_HEADER) ? (h[0] & 0x0F) * 4 : 0;
    int total_length = (buffer->length >= IP_HEADER) ? get16(h + 2) : 0;
    if (buffer->length < IP_HEADER || (h[0] >> 4) != 4 || header_length < IP_HEADER ||
        total_length < header_length || total_length > buffer->length) {
        bad_header++;
        netbuf_free(buffer);
        return;
    }
    if (net_checksum(h, header_length, 0) != 0) { bad_checksum++; netbuf_free(buffer); return; }

    unsigned int source_ip = get32(h + 12), destination_ip = get32(h + 16);
    unsigned int subnet_broadcast = (net_ip & net_mask) | ~net_mask;
    // Dopóki nie mamy adresu (net_ip równe zero), przyjmujemy tylko pakiety "do wszystkich"
    if ((destination_ip != net_ip || net_ip == 0) && destination_ip != IP_BROADCAST && destination_ip != subnet_broadcast) {
        not_for_us++;
        netbuf_free(buffer);
        return;
    }
    // Fragmenty (pakiet pocięty po drodze na kawałki) wymagałyby składania. Nie umiemy - odrzucamy i liczymy.
    if (get16(h + 6) & 0x3FFF) { fragments++; netbuf_free(buffer); return; }

    unsigned char protocol = h[9];
    buffer->network_header = buffer->data;
    buffer->length = total_length;              // Odcinamy dopełnienie, które Ethernet dodał do krótkiej ramki
    netbuf_pull(buffer, header_length);
    for (int i = 0; i < protocol_count; i++) {
        if (protocols[i].protocol == protocol) {
            protocols[i].count++;
            protocols[i].handler(buffer, source_ip, destination_ip);
            return;
        }
    }
    no_protocol++;
    netbuf_free(buffer);
}

void ip_report(void) {
    char a[16], b[16], c[16];
    kprintf("      IP: adres %s, maska %s, brama %s\n", ip_text(net_ip, a), ip_text(net_mask, b), ip_text(net_gateway, c));
    kprintf("      IP: odebrano %u pakietów, wysłano %u; odrzucono: zły nagłówek %u, zła suma %u, nie do nas %u, fragmenty %u, nieznany protokół %u\n",
            packets_in, packets_out, bad_header, bad_checksum, not_for_us, fragments, no_protocol);
    for (int i = 0; i < protocol_count; i++) kprintf("        protokół %u (%s): %u pakietów\n", protocols[i].protocol, protocols[i].name, protocols[i].count);
}

void ip_init(void) {
    eth_register(ETH_TYPE_IPV4, ip_input, "IPv4");
}
