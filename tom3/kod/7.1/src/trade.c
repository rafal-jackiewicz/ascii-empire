// --- PLIK: src/trade.c ---
// Handel złotem przez sieć. Koperta IPv4/UDP jest tu jeszcze sklejana ręcznie, jak w tomie 1,
// i wysyłana do wszystkich - ale jedzie już nową drogą: w buforze pakietu, przez warstwę
// Ethernet, a odbiór następuje w wątku poczmistrza, nie przez zaglądanie do karty co klatkę.

#include "trade.h"
#include "net.h"
#include "game.h"
#include "sync.h"
#include "timer.h"
#include "kprintf.h"

#define GAME_PORT 12345

// Suma kontrolna nagłówka IP: suma wszystkich 16-bitowych słów z "zawijaniem" przeniesień, zanegowana
static unsigned short checksum(const unsigned char* data, int bytes) {
    unsigned int sum = 0;
    for (; bytes > 1; data += 2, bytes -= 2) sum += (unsigned int)(data[0] | (data[1] << 8));
    if (bytes == 1) sum += data[0];
    sum = (sum >> 16) + (sum & 0xFFFF);
    sum += (sum >> 16);
    return (unsigned short)~sum;
}

typedef struct {
    // Nagłówek IPv4 (20 bajtów)
    unsigned char version_ihl, tos;
    unsigned short total_length, identification, flags_frag;
    unsigned char ttl, protocol;
    unsigned short ip_checksum;
    unsigned int src_ip, dest_ip;
    // Nagłówek UDP (8 bajtów)
    unsigned short src_port, dest_port, udp_length, udp_checksum;
    // Dane gry (12 bajtów)
    char message[8];
    int amount;
} __attribute__((packed)) TradePacket;

static unsigned short packet_id = 1;
static volatile int received_total = 0;         // Złoto, które przyszło, a pętla gry jeszcze go nie odebrała
static Spinlock received_lock = SPINLOCK_INIT;

void trade_send_gold(void) {
    if (!siec_gotowa || gold < 50) return;
    NetBuf* buffer = netbuf_alloc();
    if (buffer == 0) return;
    TradePacket* packet = (TradePacket*)netbuf_put(buffer, sizeof(TradePacket));

    for (int i = 0; i < 8; i++) packet->message[i] = "GOLD\0\0\0\0"[i];
    packet->amount = 50;
    packet->src_port = htons(GAME_PORT);
    packet->dest_port = htons(GAME_PORT);
    packet->udp_length = htons(8 + 12);
    packet->udp_checksum = 0;                   // Zero = suma UDP wyłączona (IPv4 to dopuszcza)
    packet->version_ihl = 0x45;                 // Wersja 4, nagłówek 5 słów po 4 bajty
    packet->tos = 0;
    packet->total_length = htons(sizeof(TradePacket));
    packet->identification = htons(packet_id++);
    packet->flags_frag = htons(0x4000);         // Nie dziel na fragmenty
    packet->ttl = 64;
    packet->protocol = 17;                      // UDP
    packet->src_ip = htonl(0xC0A8010A);         // 192.168.1.10 - adres wpisany na sztywno, jak w tomie 1
    packet->dest_ip = htonl(0xFFFFFFFF);        // Do wszystkich
    packet->ip_checksum = 0;
    packet->ip_checksum = checksum((unsigned char*)packet, 20);

    if (eth_send(buffer, eth_broadcast, ETH_TYPE_IPV4)) {
        gold_add(-50);
        kprintf("[%u] Wysłano 50 sztuk złota, w skarbcu zostało %d\n", global_ticks, gold);
    }
}

// Odbiór (wątek poczmistrza). Nie ufamy niczemu, co przyszło z sieci: długość, każde pole, kwota.
static void trade_input(NetBuf* buffer, const unsigned char* source_mac) {
    (void)source_mac;
    TradePacket* packet = (TradePacket*)buffer->data;
    if (buffer->length >= (int)sizeof(TradePacket) && packet->version_ihl == 0x45 && packet->protocol == 17 &&
        packet->dest_port == htons(GAME_PORT) && packet->message[0] == 'G' && packet->message[1] == 'O' &&
        packet->message[2] == 'L' && packet->message[3] == 'D' && packet->amount > 0 && packet->amount <= 1000) {
        // Skarbiec zmienia pętla gry, nie my: zostawiamy jej kwotę do odebrania
        spin_lock(&received_lock);
        received_total += packet->amount;
        spin_unlock(&received_lock);
    }
    netbuf_free(buffer);
}

int trade_take_received(void) {
    if (received_total == 0) return 0;
    spin_lock(&received_lock);
    int amount = received_total;
    received_total = 0;
    spin_unlock(&received_lock);
    return amount;
}

void trade_init(void) {
    eth_register(ETH_TYPE_IPV4, trade_input, "IPv4 (handel złotem)");
}
