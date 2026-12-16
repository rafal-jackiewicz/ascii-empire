// --- PLIK: src/arp.c ---
// ARP: tłumacz adresów. Koperta IP ma adres IP, ale kabel rozumie tylko adresy MAC.
// Zanim wyślemy cokolwiek do sąsiada, musimy zapytać całą sieć: "kto ma adres 10.0.2.2?".

#include "ip.h"
#include "sync.h"
#include "timer.h"
#include "kprintf.h"

#define ARP_ENTRIES   16
#define ARP_LIFETIME  6000      // Wpis jest ważny minutę (w tyknięciach zegara po 10 ms)
#define ARP_RETRY     100       // Pytanie ponawiamy co sekundę...
#define ARP_ATTEMPTS  3         // ...najwyżej trzy razy

enum { ARP_FREE = 0, ARP_ASKING, ARP_KNOWN };

typedef struct {
    int state;
    unsigned int ip;
    unsigned char mac[6];
    unsigned int deadline;      // ARP_KNOWN: kiedy wpis wygasa; ARP_ASKING: kiedy ponowić pytanie
    int attempts;
    NetBuf* waiting;            // Pakiet, który czeka na odpowiedź (najwyżej jeden)
} ArpEntry;

static ArpEntry table[ARP_ENTRIES];
static Spinlock arp_lock = SPINLOCK_INIT;
static unsigned int requests_sent = 0, requests_answered = 0, replies_received = 0, gave_up = 0, replaced_waiting = 0, malformed = 0;

// Pakiet ARP dla Ethernetu i IPv4 ma 28 bajtów:
//   0-1  rodzaj sprzętu (1 = Ethernet)      2-3  rodzaj protokołu (0x0800 = IPv4)
//   4    długość adresu sprzętowego (6)     5    długość adresu protokołu (4)
//   6-7  operacja (1 = pytanie, 2 = odpowiedź)
//   8-13 MAC nadawcy   14-17 IP nadawcy   18-23 MAC adresata   24-27 IP adresata
#define ARP_PACKET 28

static void send_packet(unsigned short operation, const unsigned char* target_mac, unsigned int target_ip) {
    NetBuf* buffer = netbuf_alloc();
    if (buffer == 0) return;
    unsigned char* p = netbuf_put(buffer, ARP_PACKET);
    put16(p, 1); put16(p + 2, ETH_TYPE_IPV4); p[4] = 6; p[5] = 4; put16(p + 6, operation);
    for (int i = 0; i < 6; i++) { p[8 + i] = my_mac[i]; p[18 + i] = (operation == 1) ? 0 : target_mac[i]; }
    put32(p + 14, net_ip);
    put32(p + 24, target_ip);
    // Pytanie idzie do wszystkich (nie wiemy przecież, do kogo); odpowiedź - wprost do pytającego
    eth_send(buffer, operation == 1 ? eth_broadcast : target_mac, ETH_TYPE_ARP);
}

static ArpEntry* find(unsigned int ip) {
    for (int i = 0; i < ARP_ENTRIES; i++) if (table[i].state != ARP_FREE && table[i].ip == ip) return &table[i];
    return 0;
}

// Wolny wpis, a gdy takiego nie ma - ten, który wygaśnie najwcześniej
static ArpEntry* allocate(void) {
    ArpEntry* oldest = &table[0];
    for (int i = 0; i < ARP_ENTRIES; i++) {
        if (table[i].state == ARP_FREE) return &table[i];
        if ((int)(table[i].deadline - oldest->deadline) < 0) oldest = &table[i];
    }
    return oldest;
}

void arp_send(NetBuf* buffer, unsigned int neighbour_ip) {
    unsigned char mac[6];
    NetBuf* dropped = 0;
    int known = 0, ask = 0;

    spin_lock(&arp_lock);
    ArpEntry* entry = find(neighbour_ip);
    if (entry != 0 && entry->state == ARP_KNOWN) {
        for (int i = 0; i < 6; i++) mac[i] = entry->mac[i];
        known = 1;
    } else {
        if (entry == 0) {                       // Pierwszy pakiet do tego sąsiada: zakładamy wpis i pytamy
            entry = allocate();
            dropped = entry->waiting;           // (Jeśli przejęliśmy cudzy wpis, jego czekający pakiet przepada)
            entry->state = ARP_ASKING;
            entry->ip = neighbour_ip;
            entry->attempts = 1;
            entry->deadline = global_ticks + ARP_RETRY;
            entry->waiting = 0;
            ask = 1;
        }
        if (entry->waiting != 0) { dropped = entry->waiting; replaced_waiting++; }     // Miejsce jest tylko na jeden
        entry->waiting = buffer;
    }
    spin_unlock(&arp_lock);

    // Wysyłamy już BEZ blokady: sterownik karty ma własną, a trzymanie dwóch naraz to proszenie się o zakleszczenie
    if (known) eth_send(buffer, mac, ETH_TYPE_IPV4);
    if (dropped != 0) netbuf_free(dropped);
    if (ask) { requests_sent++; send_packet(1, 0, neighbour_ip); }
}

static void arp_input(NetBuf* buffer, const unsigned char* source_mac) {
    (void)source_mac;
    const unsigned char* p = buffer->data;
    if (buffer->length < ARP_PACKET || get16(p) != 1 || get16(p + 2) != ETH_TYPE_IPV4 || p[4] != 6 || p[5] != 4) {
        malformed++;
        netbuf_free(buffer);
        return;
    }
    unsigned short operation = get16(p + 6);
    unsigned int sender_ip = get32(p + 14), target_ip = get32(p + 24);
    unsigned char sender_mac[6];
    for (int i = 0; i < 6; i++) sender_mac[i] = p[8 + i];
    netbuf_free(buffer);

    // Uczymy się adresu nadawcy, jeśli (a) już o niego pytaliśmy albo go znamy, (b) pakiet jest do nas.
    // Obcych rozmów nie zapamiętujemy - tablica zapełniłaby się adresami, z którymi nigdy nie rozmawiamy.
    NetBuf* release = 0;
    spin_lock(&arp_lock);
    ArpEntry* entry = find(sender_ip);
    if (entry == 0 && target_ip == net_ip && sender_ip != 0) { entry = allocate(); release = entry->waiting; entry->waiting = 0; entry->state = ARP_FREE; }
    NetBuf* waiting = 0;
    if (entry != 0) {
        if (entry->state == ARP_ASKING && operation == 2) replies_received++;
        entry->state = ARP_KNOWN;
        entry->ip = sender_ip;
        for (int i = 0; i < 6; i++) entry->mac[i] = sender_mac[i];
        entry->deadline = global_ticks + ARP_LIFETIME;
        waiting = entry->waiting;               // Pakiet, który czekał na tę odpowiedź, może wreszcie jechać
        entry->waiting = 0;
    }
    spin_unlock(&arp_lock);

    if (release != 0) netbuf_free(release);
    if (waiting != 0) eth_send(waiting, sender_mac, ETH_TYPE_IPV4);
    if (operation == 1 && target_ip == net_ip && net_ip != 0) {     // Ktoś pyta o NASZ adres: odpowiadamy
        requests_answered++;
        send_packet(2, sender_mac, sender_ip);
    }
}

// Co 100 ms: ponawianie pytań bez odpowiedzi i sprzątanie wygasłych wpisów
static void arp_tick(void) {
    for (int i = 0; i < ARP_ENTRIES; i++) {
        unsigned int ask_ip = 0;
        NetBuf* dropped = 0;
        spin_lock(&arp_lock);
        ArpEntry* entry = &table[i];
        if (entry->state != ARP_FREE && (int)(global_ticks - entry->deadline) >= 0) {
            if (entry->state == ARP_ASKING && entry->attempts < ARP_ATTEMPTS) {
                entry->attempts++;
                entry->deadline = global_ticks + ARP_RETRY;
                ask_ip = entry->ip;
            } else {
                if (entry->state == ARP_ASKING) {       // Trzy pytania, zero odpowiedzi: takiego sąsiada nie ma
                    gave_up++;
                    char text[16];
                    kprintf("[%u] ARP: nikt nie odpowiada na pytanie o %s - pakiet przepada\n", global_ticks, ip_text(entry->ip, text));
                }
                dropped = entry->waiting;
                entry->waiting = 0;
                entry->state = ARP_FREE;
            }
        }
        spin_unlock(&arp_lock);
        if (dropped != 0) netbuf_free(dropped);
        if (ask_ip != 0) { requests_sent++; send_packet(1, 0, ask_ip); }
    }
}

void arp_report(void) {
    char text[16];
    kprintf("      ARP: pytań wysłanych %u, odpowiedzi odebranych %u, cudzych pytań obsłużonych %u, bez odpowiedzi %u, wypartych pakietów %u, błędnych %u\n",
            requests_sent, replies_received, requests_answered, gave_up, replaced_waiting, malformed);
    for (int i = 0; i < ARP_ENTRIES; i++) {
        if (table[i].state == ARP_FREE) continue;
        const unsigned char* m = table[i].mac;
        if (table[i].state == ARP_KNOWN)
            kprintf("        %s -> %02x:%02x:%02x:%02x:%02x:%02x (ważny jeszcze %d s)\n", ip_text(table[i].ip, text), m[0], m[1], m[2], m[3], m[4], m[5],
                    (int)(table[i].deadline - global_ticks) / 100);
        else
            kprintf("        %s -> pytamy (próba %d z %d)\n", ip_text(table[i].ip, text), table[i].attempts, ARP_ATTEMPTS);
    }
}

void arp_init(void) {
    eth_register(ETH_TYPE_ARP, arp_input, "ARP");
    net_timer_register(arp_tick);
}
