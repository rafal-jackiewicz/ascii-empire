// --- PLIK: src/trade.c ---
// Handel złotem przez sieć: 12 bajtów danych gry w datagramie UDP na port 12345.
// Z kodu z tomu 1 zostały już tylko te dane - wszystkie koperty robią warstwy.

#include "trade.h"
#include "udp.h"
#include "game.h"
#include "sync.h"
#include "timer.h"
#include "kprintf.h"

#define GAME_PORT 12345
#define TRADE_DATA 12           // "GOLD" dopełnione zerami do 8 bajtów + kwota (4 bajty)

static volatile int received_total = 0;         // Złoto, które przyszło, a pętla gry jeszcze go nie odebrała
static Spinlock received_lock = SPINLOCK_INIT;

void trade_send_gold(void) {
    if (!siec_gotowa || gold < 50) return;
    NetBuf* buffer = netbuf_alloc();
    if (buffer == 0) return;
    unsigned char* p = netbuf_put(buffer, TRADE_DATA);
    for (int i = 0; i < 8; i++) p[i] = (unsigned char)"GOLD\0\0\0\0"[i];
    p[8] = 50; p[9] = 0; p[10] = 0; p[11] = 0;      // Kwota - jak w tomie 1, od najmłodszego bajtu
    udp_send(buffer, IP_BROADCAST, GAME_PORT, GAME_PORT);
    gold_add(-50);
    kprintf("[%u] Wysłano 50 sztuk złota, w skarbcu zostało %d\n", global_ticks, gold);
}

// Odbiór (wątek poczmistrza). Koperty sprawdziły już warstwy; nam zostają dane gry.
static void trade_input(NetBuf* buffer, unsigned int source_ip, unsigned short source_port) {
    (void)source_ip; (void)source_port;
    const unsigned char* p = buffer->data;
    if (buffer->length >= TRADE_DATA && p[0] == 'G' && p[1] == 'O' && p[2] == 'L' && p[3] == 'D') {
        int amount = (int)(p[8] | (p[9] << 8) | (p[10] << 16) | ((unsigned int)p[11] << 24));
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
    udp_bind(GAME_PORT, trade_input, "handel złotem");
}
