// --- PLIK: src/trade.c ---
// Handel złotem przez sieć. Kopertę IP i ramkę Ethernet robią już warstwy z prawdziwego zdarzenia;
// nagłówek UDP (8 bajtów) sklejamy jeszcze ręcznie - do następnego podrozdziału.

#include "trade.h"
#include "ip.h"
#include "game.h"
#include "sync.h"
#include "timer.h"
#include "kprintf.h"

#define GAME_PORT 12345
#define UDP_HEADER 8
#define TRADE_DATA 12           // "GOLD" dopełnione zerami do 8 bajtów + kwota (4 bajty)

static volatile int received_total = 0;         // Złoto, które przyszło, a pętla gry jeszcze go nie odebrała
static Spinlock received_lock = SPINLOCK_INIT;

void trade_send_gold(void) {
    if (!siec_gotowa || gold < 50) return;
    NetBuf* buffer = netbuf_alloc();
    if (buffer == 0) return;
    unsigned char* p = netbuf_put(buffer, UDP_HEADER + TRADE_DATA);
    put16(p, GAME_PORT);                        // Port nadawcy
    put16(p + 2, GAME_PORT);                    // Port adresata
    put16(p + 4, UDP_HEADER + TRADE_DATA);      // Długość nagłówka UDP z danymi
    put16(p + 6, 0);                            // Zero = suma UDP wyłączona (IPv4 to dopuszcza)
    for (int i = 0; i < 8; i++) p[8 + i] = (unsigned char)"GOLD\0\0\0\0"[i];
    p[16] = 50; p[17] = 0; p[18] = 0; p[19] = 0;    // Kwota - jak w tomie 1, od najmłodszego bajtu
    ip_send(buffer, IP_BROADCAST, IP_PROTOCOL_UDP);
    gold_add(-50);
    kprintf("[%u] Wysłano 50 sztuk złota, w skarbcu zostało %d\n", global_ticks, gold);
}

// Odbiór (wątek poczmistrza). Warstwa IP sprawdziła już kopertę; nam zostaje UDP i dane gry.
static void trade_input(NetBuf* buffer, unsigned int source_ip, unsigned int destination_ip) {
    (void)source_ip; (void)destination_ip;
    const unsigned char* p = buffer->data;
    if (buffer->length >= UDP_HEADER + TRADE_DATA && get16(p + 2) == GAME_PORT &&
        p[8] == 'G' && p[9] == 'O' && p[10] == 'L' && p[11] == 'D') {
        int amount = (int)(p[16] | (p[17] << 8) | (p[18] << 16) | ((unsigned int)p[19] << 24));
        if (amount > 0 && amount <= 1000) {
            // Skarbiec zmienia pętla gry, nie my: zostawiamy jej kwotę do odebrania
            spin_lock(&received_lock);
            received_total += amount;
            spin_unlock(&received_lock);
        }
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
    ip_register(IP_PROTOCOL_UDP, trade_input, "UDP (handel złotem)");
}
