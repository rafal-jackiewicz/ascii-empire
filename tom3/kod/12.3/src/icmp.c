// --- PLIK: src/icmp.c ---
// ICMP: wiadomości służbowe Internetu. Obsługujemy najsłynniejszą parę - pytanie i odpowiedź "echo",
// z których korzysta program ping.

#include "ip.h"
#include "sync.h"
#include "task.h"
#include "timer.h"
#include "hpet.h"
#include "kprintf.h"

// Nagłówek ICMP dla echa ma 8 bajtów:
//   0  rodzaj (8 = pytanie, 0 = odpowiedź)   1  kod (0)   2-3  suma kontrolna CAŁEJ wiadomości
//   4-5  identyfikator (odróżnia jednego pytającego od drugiego)   6-7  numer kolejny
#define ICMP_HEADER 8
#define PING_COUNT 4
#define PING_DATA 56            // Tyle danych wysyła tradycyjnie program ping

static unsigned int echo_answered = 0, echo_replies = 0, bad_messages = 0, other_messages = 0, unreachable_sent = 0, unreachable_received = 0;

// Jedna seria "ping" naraz
static struct {
    int active;
    unsigned int destination;
    unsigned short id;
    unsigned long long sent_ns[PING_COUNT];     // Kiedy wyszło każde pytanie (zegar HPET, jeśli jest)
    unsigned int sent_ticks[PING_COUNT];
    int answered[PING_COUNT];
} ping;
static Spinlock ping_lock = SPINLOCK_INIT;
static unsigned short next_ping_id = 0x4145;    // "AE"

static void icmp_input(NetBuf* buffer, unsigned int source_ip, unsigned int destination_ip) {
    unsigned char* m = buffer->data;
    char text[16];
    if (buffer->length < ICMP_HEADER || net_checksum(m, buffer->length, 0) != 0) { bad_messages++; netbuf_free(buffer); return; }

    if (m[0] == 8 && m[1] == 0) {
        // PYTANIE. Odpowiedź to ta sama wiadomość ze zmienionym rodzajem - dane odsyłamy co do bajtu.
        // Na pytania wysłane "do wszystkich" nie odpowiadamy: tak dawniej zalewano ofiary odpowiedziami.
        if (destination_ip != net_ip) { other_messages++; netbuf_free(buffer); return; }
        m[0] = 0;
        put16(m + 2, 0);
        put16(m + 2, net_checksum(m, buffer->length, 0));
        echo_answered++;
        ip_send(buffer, source_ip, IP_PROTOCOL_ICMP);   // Ten sam bufor rusza w drogę powrotną
        return;
    }
    if (m[0] == 0 && m[1] == 0) {
        // ODPOWIEDŹ. Czy to na nasze pytanie? Zgadzać się musi adres, identyfikator i numer.
        unsigned short id = get16(m + 4), sequence = get16(m + 6);
        int bytes = buffer->length - ICMP_HEADER;
        long long microseconds = -1;
        unsigned int ticks = 0;
        spin_lock(&ping_lock);
        int ours = ping.active && source_ip == ping.destination && id == ping.id && sequence >= 1 && sequence <= PING_COUNT && !ping.answered[sequence - 1];
        if (ours) {
            ping.answered[sequence - 1] = 1;
            if (hpet_present) microseconds = (long long)((hpet_now_ns() - ping.sent_ns[sequence - 1]) / 1000);
            ticks = global_ticks - ping.sent_ticks[sequence - 1];
        }
        spin_unlock(&ping_lock);
        if (ours) {
            echo_replies++;
            if (microseconds >= 0) kprintf("[%u] Ping: odpowiedź od %s: numer %u, %d bajtów, czas %u.%03u ms\n", global_ticks, ip_text(source_ip, text),
                                           sequence, bytes, (unsigned int)(microseconds / 1000), (unsigned int)(microseconds % 1000));
            else kprintf("[%u] Ping: odpowiedź od %s: numer %u, %d bajtów, czas około %u ms\n", global_ticks, ip_text(source_ip, text), sequence, bytes, ticks * 10);
        } else other_messages++;
        netbuf_free(buffer);
        return;
    }
    if (m[0] == 3) {
        // "ADRESAT NIEOSIĄGALNY": ktoś po drodze (albo sam adresat) nie mógł dostarczyć naszego pakietu.
        // W środku jest początek pakietu, który zawinił - po nim można poznać, czego dotyczy skarga.
        unreachable_received++;
        // Do dziennika trafiają tylko trzy pierwsze: kto uparcie puka w zamknięte drzwi, zalałby dziennik skargami
        if (unreachable_received <= 3) kprintf("[%u] ICMP: %s zgłasza \"adresat nieosiągalny\", kod %u%s\n", global_ticks, ip_text(source_ip, text), m[1],
                m[1] == 3 ? " (nikt nie słucha na tym porcie)" : "");
        netbuf_free(buffer);
        return;
    }
    other_messages++;
    netbuf_free(buffer);
}

// Wiadomość o błędzie: rodzaj 3, kod, suma, cztery bajty zer, a potem nagłówek IP pakietu, który
// zawinił, i pierwsze 8 bajtów jego zawartości (akurat tyle, by zmieściły się numery portów).
void icmp_unreachable(NetBuf* offending, unsigned int source_ip, unsigned char code) {
    const unsigned char* original = offending->network_header;
    int header_length = (original[0] & 0x0F) * 4, copy = header_length + 8;
    NetBuf* buffer = netbuf_alloc();
    if (buffer != 0) {
        unsigned char* m = netbuf_put(buffer, ICMP_HEADER + copy);
        m[0] = 3; m[1] = code; put16(m + 2, 0); put32(m + 4, 0);
        for (int i = 0; i < copy; i++) m[ICMP_HEADER + i] = original[i];
        put16(m + 2, net_checksum(m, ICMP_HEADER + copy, 0));
        unreachable_sent++;
        ip_send(buffer, source_ip, IP_PROTOCOL_ICMP);
    }
    netbuf_free(offending);
}

// Seria pytań idzie we własnym, krótko żyjącym wątku: między pytaniami trzeba czekać sekundę,
// a ani pętla gry, ani poczmistrz czekać nie mogą.
static void ping_thread(void* arg) {
    (void)arg;
    char text[16];
    kprintf("[%u] Ping: pytam %s, %d razy po %d bajtów\n", global_ticks, ip_text(ping.destination, text), PING_COUNT, PING_DATA);
    for (int n = 1; n <= PING_COUNT; n++) {
        NetBuf* buffer = netbuf_alloc();
        if (buffer != 0) {
            unsigned char* m = netbuf_put(buffer, ICMP_HEADER + PING_DATA);
            m[0] = 8; m[1] = 0; put16(m + 2, 0);
            put16(m + 4, ping.id);
            put16(m + 6, (unsigned short)n);
            for (int i = 0; i < PING_DATA; i++) m[ICMP_HEADER + i] = (unsigned char)('a' + i % 26);
            put16(m + 2, net_checksum(m, ICMP_HEADER + PING_DATA, 0));
            spin_lock(&ping_lock);
            ping.sent_ticks[n - 1] = global_ticks;
            if (hpet_present) ping.sent_ns[n - 1] = hpet_now_ns();
            spin_unlock(&ping_lock);
            ip_send(buffer, ping.destination, IP_PROTOCOL_ICMP);
        }
        task_sleep(100);
    }
    task_sleep(100);                            // Jeszcze sekunda na spóźnione odpowiedzi
    spin_lock(&ping_lock);
    int received = 0;
    for (int i = 0; i < PING_COUNT; i++) received += ping.answered[i];
    ping.active = 0;
    spin_unlock(&ping_lock);
    kprintf("[%u] Ping: %s - wysłano %d, odebrano %d, zgubiono %d\n", global_ticks, ip_text(ping.destination, text), PING_COUNT, received, PING_COUNT - received);
}

void icmp_ping(unsigned int destination_ip) {
    spin_lock(&ping_lock);
    int busy = ping.active;
    if (!busy) {
        ping.active = 1;
        ping.destination = destination_ip;
        ping.id = next_ping_id++;
        for (int i = 0; i < PING_COUNT; i++) ping.answered[i] = 0;
    }
    spin_unlock(&ping_lock);
    if (busy) { kprintf("[%u] Ping: poprzednia seria jeszcze trwa\n", global_ticks); return; }
    task_create("ping", ping_thread, 0);
}

void icmp_report(void) {
    kprintf("      ICMP: cudzych pytań echo obsłużonych %u, odpowiedzi na nasze pytania %u, błędnych wiadomości %u, pozostałych %u\n",
            echo_answered, echo_replies, bad_messages, other_messages);
    kprintf("      ICMP: \"adresat nieosiągalny\" wysłano %u, odebrano %u\n", unreachable_sent, unreachable_received);
}

void icmp_init(void) {
    ip_register(IP_PROTOCOL_ICMP, icmp_input, "ICMP");
}
