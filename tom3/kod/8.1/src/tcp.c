// --- PLIK: src/tcp.c ---
// TCP: uścisk dłoni, numery kolejne, potwierdzenia, zamykanie.
// W tej wersji zakładamy jeszcze, że sieć niczego nie gubi - naprawi to rozdział 8.2.

#include "tcp.h"
#include "udp.h"
#include "sync.h"
#include "task.h"
#include "timer.h"
#include "hpet.h"
#include "kprintf.h"

#define MAX_CONNECTIONS 12
#define BUFFER_SIZE 4096            // Bufor nadawczy i odbiorczy każdego połączenia
#define DEFAULT_MSS 536             // Największy segment, jeśli druga strona nie powie inaczej (wartość ze standardu)
#define OUR_MSS 1460                // Ramka Ethernet 1500 - nagłówek IP 20 - nagłówek TCP 20
#define BACKLOG 4                   // Ile nawiązanych połączeń może czekać na tcp_accept
#define TIME_WAIT_TICKS 200         // Dwie sekundy "żałoby" po zamknięciu (standard każe znacznie dłużej)

struct TcpConnection {
    int state;
    unsigned int remote_ip;
    unsigned short local_port, remote_port;

    // NADAWANIE. Numery kolejne liczą BAJTY strumienia (plus po jednym za SYN i za FIN).
    unsigned int iss;               // Nasz numer początkowy
    unsigned int snd_una;           // Pierwszy bajt, którego druga strona jeszcze NIE potwierdziła
    unsigned int snd_nxt;           // Następny bajt, który wyślemy
    unsigned int snd_wnd;           // Okno drugiej strony: ile bajtów zgodziła się przyjąć
    unsigned short mss;             // Największy segment, jaki wolno jej wysłać
    unsigned char send_buffer[BUFFER_SIZE];     // Bajty od snd_una: wysłane-niepotwierdzone, potem niewysłane
    int send_start, send_length;    // Bufor kołowy: gdzie leży bajt snd_una i ile bajtów czeka
    int fin_wanted, fin_sent;       // Program zamknął połączenie; FIN już poszedł

    // ODBIÓR
    unsigned int irs;               // Numer początkowy drugiej strony
    unsigned int rcv_nxt;           // Następny bajt, którego się spodziewamy
    unsigned char receive_buffer[BUFFER_SIZE];
    int receive_start, receive_length;
    int fin_received;               // Druga strona skończyła nadawać
    int reset;                      // Połączenie zerwane (RST albo brak odpowiedzi)

    // Czekanie: wątki śpią na semaforze, a każda zmiana stanu budzi wszystkich czekających
    Semaphore event;
    int waiters;
    unsigned int deadline;          // TIME_WAIT: kiedy zwolnić; SYN_SENT: kiedy się poddać

    // Słuchacz: kolejka nawiązanych połączeń
    TcpConnection* parent;
    TcpConnection* backlog[BACKLOG];
    int backlog_count;
    int owned;                      // 1 = połączenie należy do programu (ma je zwolnić tcp_close)
};

static TcpConnection connections[MAX_CONNECTIONS];
static Spinlock tcp_lock = SPINLOCK_INIT;
static unsigned short next_port = 49152;        // Porty "ulotne" dla połączeń wychodzących
static unsigned int segments_in = 0, segments_out = 0, bad_segments = 0, resets_sent = 0, resets_received = 0;
static unsigned int opened_active = 0, opened_passive = 0, out_of_order = 0;

static const char* state_names[] = { "CLOSED", "LISTEN", "SYN_SENT", "SYN_RECEIVED", "ESTABLISHED", "FIN_WAIT_1", "FIN_WAIT_2",
                                     "CLOSE_WAIT", "CLOSING", "LAST_ACK", "TIME_WAIT" };
const char* tcp_state_name(int state) { return state_names[state]; }
unsigned int tcp_remote_ip(TcpConnection* c) { return c->remote_ip; }
unsigned short tcp_remote_port(TcpConnection* c) { return c->remote_port; }

// Numery kolejne mają 32 bity i "przekręcają się" przez zero. Porównujemy je więc przez różnicę
// traktowaną jako liczba ze znakiem - ta sama sztuczka co przy licznikach czasu.
static int seq_before(unsigned int a, unsigned int b) { return (int)(a - b) < 0; }

// --- Czekanie i budzenie (wołane z założoną blokadą tcp_lock) ---
static void wake(TcpConnection* c) {
    while (c->waiters > 0) { c->waiters--; sem_up(&c->event); }
}

static void wait_for_event(TcpConnection* c) {
    c->waiters++;
    spin_unlock(&tcp_lock);
    sem_down(&c->event);
    spin_lock(&tcp_lock);
}

static TcpConnection* allocate(void) {
    for (int i = 0; i < MAX_CONNECTIONS; i++) {
        TcpConnection* c = &connections[i];
        if (c->state == TCP_CLOSED && !c->owned) {
            int waiters = c->waiters;
            Semaphore event = c->event;
            unsigned char* raw = (unsigned char*)c;
            for (unsigned int k = 0; k < sizeof(TcpConnection); k++) raw[k] = 0;
            c->event = event; c->waiters = waiters;
            c->mss = DEFAULT_MSS;
            return c;
        }
    }
    return 0;
}

// Numer początkowy nie powinien być przewidywalny (ktoś obcy mógłby podszyć się pod połączenie).
// Mieszamy zegar o dużej rozdzielczości z licznikiem.
static unsigned int new_iss(void) {
    static unsigned int counter = 0x1D2C3B4A;
    counter = counter * 1103515245u + 12345u;
    return counter ^ (hpet_present ? (unsigned int)hpet_counter() : global_ticks * 2654435761u);
}

// =====================================================================
// WYSYŁANIE SEGMENTU
// Nagłówek TCP ma 20 bajtów:
//   0-1   port nadawcy            2-3   port adresata
//   4-7   numer kolejny pierwszego bajtu danych w tym segmencie
//   8-11  potwierdzenie: numer następnego bajtu, którego SIĘ SPODZIEWAM
//   12    długość nagłówka w słowach 4-bajtowych (w górnych 4 bitach)
//   13    znaczniki            14-15 okno: ile bajtów mogę jeszcze przyjąć
//   16-17 suma kontrolna (z pseudonagłówkiem, jak w UDP)      18-19 wskaźnik pilnych danych (nie używamy: zero)
// =====================================================================
static void send_raw(unsigned int ip, unsigned short local_port, unsigned short remote_port, unsigned int seq, unsigned int ack,
                     unsigned char flags, unsigned short window, const unsigned char* data, int length, int mss_option) {
    NetBuf* buffer = netbuf_alloc();
    if (buffer == 0) return;
    if (length > 0) {
        unsigned char* place = netbuf_put(buffer, length);
        for (int i = 0; i < length; i++) place[i] = data[i];
    }
    int header = TCP_HEADER + (mss_option ? 4 : 0);
    unsigned char* h = netbuf_push(buffer, header);
    put16(h, local_port); put16(h + 2, remote_port);
    put32(h + 4, seq); put32(h + 8, ack);
    h[12] = (unsigned char)((header / 4) << 4);
    h[13] = flags;
    put16(h + 14, window);
    put16(h + 16, 0); put16(h + 18, 0);
    if (mss_option) { h[20] = 2; h[21] = 4; put16(h + 22, OUR_MSS); }  // Opcja 2: "największy segment, jaki przyjmę"
    put16(h + 16, net_checksum(h, buffer->length, transport_sum(net_ip, ip, IP_PROTOCOL_TCP, buffer->length)));
    segments_out++;
    ip_send(buffer, ip, IP_PROTOCOL_TCP);
}

static unsigned short our_window(TcpConnection* c) { return (unsigned short)(BUFFER_SIZE - c->receive_length); }

// Segment bez danych: samo potwierdzenie albo sam znacznik
static void send_flags(TcpConnection* c, unsigned char flags, unsigned int seq) {
    send_raw(c->remote_ip, c->local_port, c->remote_port, seq, c->rcv_nxt, flags, our_window(c), 0, 0, (flags & TCP_SYN) != 0);
}

// Wysyła z bufora nadawczego wszystko, na co pozwala okno drugiej strony, w kawałkach nie większych niż MSS.
// Na końcu, jeśli program zamknął połączenie i bufor jest pusty - znacznik FIN.
static void output(TcpConnection* c) {
    unsigned char segment[OUR_MSS];
    for (;;) {
        int sent = (int)(c->snd_nxt - c->snd_una);              // Tyle bajtów bufora już poszło w sieć
        int available = c->send_length - sent;                  // Tyle czeka na wysłanie
        int window = (int)c->snd_wnd - sent;                    // Tyle jeszcze zmieści się w oknie adresata
        int length = available;
        if (length > window) length = window;
        if (length > c->mss) length = c->mss;
        if (length <= 0) break;
        for (int i = 0; i < length; i++) segment[i] = c->send_buffer[(c->send_start + sent + i) % BUFFER_SIZE];
        send_raw(c->remote_ip, c->local_port, c->remote_port, c->snd_nxt, c->rcv_nxt, TCP_ACK | TCP_PSH, our_window(c), segment, length, 0);
        c->snd_nxt += (unsigned int)length;
    }
    if (c->fin_wanted && !c->fin_sent && (int)(c->snd_nxt - c->snd_una) == c->send_length) {
        send_flags(c, TCP_FIN | TCP_ACK, c->snd_nxt);
        c->snd_nxt++;                                           // FIN zajmuje jeden numer kolejny, jak bajt danych
        c->fin_sent = 1;
        if (c->state == TCP_ESTABLISHED) c->state = TCP_FIN_WAIT_1;
        else if (c->state == TCP_CLOSE_WAIT) c->state = TCP_LAST_ACK;
    }
}

// Połączenie przestaje istnieć (dla sieci). Jeśli trzyma je program, struktura czeka na jego tcp_close.
static void drop(TcpConnection* c, int was_reset) {
    if (was_reset) c->reset = 1;
    c->state = TCP_CLOSED;
    wake(c);
}

// =====================================================================
// ODBIÓR SEGMENTU (wątek poczmistrza)
// =====================================================================
static void tcp_input(NetBuf* buffer, unsigned int source_ip, unsigned int destination_ip) {
    const unsigned char* h = buffer->data;
    segments_in++;
    int header = (buffer->length >= TCP_HEADER) ? (h[12] >> 4) * 4 : 0;
    if (header < TCP_HEADER || header > buffer->length || destination_ip != net_ip ||
        net_checksum(h, buffer->length, transport_sum(source_ip, destination_ip, IP_PROTOCOL_TCP, buffer->length)) != 0) {
        bad_segments++;
        netbuf_free(buffer);
        return;
    }
    unsigned short source_port = get16(h), destination_port = get16(h + 2);
    unsigned int seq = get32(h + 4), ack = get32(h + 8);
    unsigned char flags = h[13];
    unsigned short window = get16(h + 14);
    const unsigned char* data = h + header;
    int length = buffer->length - header;

    // Opcje (między 20. bajtem a końcem nagłówka): szukamy tylko MSS, resztę przeskakujemy
    unsigned short peer_mss = 0;
    for (int at = TCP_HEADER; at < header; ) {
        if (h[at] == 0) break;                                  // Koniec opcji
        if (h[at] == 1) { at++; continue; }                     // Wypełniacz
        if (at + 1 >= header || h[at + 1] < 2 || at + h[at + 1] > header) break;
        if (h[at] == 2 && h[at + 1] == 4) peer_mss = get16(h + at + 2);
        at += h[at + 1];
    }

    spin_lock(&tcp_lock);
    // Do kogo ten segment? Najpierw szukamy połączenia o dokładnie tej czwórce (adresy i porty),
    // potem słuchacza na porcie.
    TcpConnection* c = 0;
    TcpConnection* listener = 0;
    for (int i = 0; i < MAX_CONNECTIONS; i++) {
        TcpConnection* k = &connections[i];
        if (k->state == TCP_CLOSED || k->local_port != destination_port) continue;
        if (k->state == TCP_LISTEN) listener = k;
        else if (k->remote_ip == source_ip && k->remote_port == source_port) c = k;
    }

    if (c == 0 && listener != 0 && (flags & (TCP_SYN | TCP_ACK | TCP_RST)) == TCP_SYN) {
        // KTOŚ PUKA: pierwszy krok uścisku dłoni. Zakładamy połączenie i odpowiadamy SYN+ACK.
        c = allocate();
        if (c != 0) {
            c->state = TCP_SYN_RECEIVED;
            c->parent = listener;
            c->remote_ip = source_ip; c->remote_port = source_port; c->local_port = destination_port;
            c->irs = seq; c->rcv_nxt = seq + 1;                 // SYN zajmuje jeden numer
            c->iss = new_iss(); c->snd_una = c->iss; c->snd_nxt = c->iss + 1;
            c->snd_wnd = window;
            if (peer_mss != 0) c->mss = peer_mss < OUR_MSS ? peer_mss : OUR_MSS;
            c->deadline = global_ticks + 500;
            send_flags(c, TCP_SYN | TCP_ACK, c->iss);
        }
        spin_unlock(&tcp_lock);
        netbuf_free(buffer);
        return;
    }

    if (c == 0) {
        // NIKT TAKI TU NIE MIESZKA. Odpowiadamy RST - chyba że sam segment był RST (inaczej dwa
        // komputery mogłyby odbijać je do siebie bez końca).
        spin_unlock(&tcp_lock);
        if (!(flags & TCP_RST)) {
            resets_sent++;
            if (flags & TCP_ACK) send_raw(source_ip, destination_port, source_port, ack, 0, TCP_RST, 0, 0, 0, 0);
            else send_raw(source_ip, destination_port, source_port, 0, seq + (unsigned int)length + ((flags & TCP_SYN) ? 1 : 0), TCP_RST | TCP_ACK, 0, 0, 0, 0);
        }
        netbuf_free(buffer);
        return;
    }

    if (c->state == TCP_SYN_SENT) {
        // MY PUKALIŚMY. Poprawna odpowiedź to SYN+ACK potwierdzający nasz numer początkowy.
        if ((flags & TCP_ACK) && ack != c->iss + 1) {
            if (!(flags & TCP_RST)) { resets_sent++; send_raw(source_ip, destination_port, source_port, ack, 0, TCP_RST, 0, 0, 0, 0); }
        } else if (flags & TCP_RST) {
            if (flags & TCP_ACK) { resets_received++; drop(c, 1); }     // "Nikt tu nie słucha"
        } else if ((flags & (TCP_SYN | TCP_ACK)) == (TCP_SYN | TCP_ACK)) {
            c->irs = seq; c->rcv_nxt = seq + 1;
            c->snd_una = ack; c->snd_wnd = window;
            if (peer_mss != 0) c->mss = peer_mss < OUR_MSS ? peer_mss : OUR_MSS;
            c->state = TCP_ESTABLISHED;
            opened_active++;
            send_flags(c, TCP_ACK, c->snd_nxt);                 // Trzeci krok uścisku dłoni
            wake(c);
        }
        spin_unlock(&tcp_lock);
        netbuf_free(buffer);
        return;
    }

    // --- Połączenie już istnieje. Kolejność sprawdzeń wzorowana na RFC 793 (RST tylko z dokładnym numerem: RFC 5961). ---
    if (flags & TCP_RST) {
        if (seq == c->rcv_nxt) { resets_received++; drop(c, 1); }   // RST z numerem spoza oczekiwań ignorujemy
        spin_unlock(&tcp_lock);
        netbuf_free(buffer);
        return;
    }
    if (seq != c->rcv_nxt) {
        // Segment nie zaczyna się tam, gdzie skończył poprzedni: duplikat albo coś zginęło po drodze.
        // Odrzucamy go, ale przypominamy potwierdzeniem, na który bajt czekamy.
        out_of_order++;
        send_flags(c, TCP_ACK, c->snd_nxt);
        spin_unlock(&tcp_lock);
        netbuf_free(buffer);
        return;
    }
    if (flags & TCP_SYN) {                                      // SYN w środku rozmowy to błąd protokołu
        resets_sent++;
        send_raw(source_ip, destination_port, source_port, c->snd_nxt, 0, TCP_RST, 0, 0, 0, 0);
        drop(c, 1);
        spin_unlock(&tcp_lock);
        netbuf_free(buffer);
        return;
    }
    if (!(flags & TCP_ACK)) { spin_unlock(&tcp_lock); netbuf_free(buffer); return; }

    // POTWIERDZENIE. Wszystko przed numerem "ack" dotarło: te bajty można wyrzucić z bufora nadawczego.
    if (seq_before(c->snd_una, ack) && !seq_before(c->snd_nxt, ack)) {
        int acked = (int)(ack - c->snd_una);
        int fin_acked = c->fin_sent && ack == c->snd_nxt;       // Potwierdzono także nasz FIN
        if (c->state == TCP_SYN_RECEIVED) {
            acked = 0;                                          // To potwierdzenie naszego SYN, nie danych
            c->state = TCP_ESTABLISHED;
            opened_passive++;
            if (c->parent != 0 && c->parent->state == TCP_LISTEN && c->parent->backlog_count < BACKLOG) {
                c->parent->backlog[c->parent->backlog_count++] = c;
                c->owned = 1;                                   // Od teraz czeka na tcp_accept
                wake(c->parent);
            } else {
                resets_sent++;
                send_raw(source_ip, destination_port, source_port, ack, 0, TCP_RST, 0, 0, 0, 0);
                drop(c, 1);
                spin_unlock(&tcp_lock);
                netbuf_free(buffer);
                return;
            }
        } else if (fin_acked) acked--;
        c->snd_una = ack;
        c->send_start = (c->send_start + acked) % BUFFER_SIZE;
        c->send_length -= acked;
        if (fin_acked) {
            if (c->state == TCP_FIN_WAIT_1) c->state = TCP_FIN_WAIT_2;
            else if (c->state == TCP_CLOSING) { c->state = TCP_TIME_WAIT; c->deadline = global_ticks + TIME_WAIT_TICKS; }
            else if (c->state == TCP_LAST_ACK) drop(c, 0);
        }
        wake(c);                                                // W buforze nadawczym zrobiło się miejsce
    }
    c->snd_wnd = window;

    // DANE. Bierzemy tyle, ile mieści bufor odbiorczy (druga strona zna jego rozmiar z pola "okno").
    int accepted = 0;
    if (length > 0 && !c->fin_received && c->state != TCP_CLOSED) {
        accepted = BUFFER_SIZE - c->receive_length;
        if (accepted > length) accepted = length;
        for (int i = 0; i < accepted; i++) c->receive_buffer[(c->receive_start + c->receive_length + i) % BUFFER_SIZE] = data[i];
        c->receive_length += accepted;
        c->rcv_nxt += (unsigned int)accepted;
    }
    // FIN: "skończyłem nadawać". Liczy się dopiero, gdy przyjęliśmy wszystkie dane, które go poprzedzały.
    if ((flags & TCP_FIN) && accepted == length && !c->fin_received && c->state != TCP_CLOSED) {
        c->fin_received = 1;
        c->rcv_nxt++;
        if (c->state == TCP_ESTABLISHED) c->state = TCP_CLOSE_WAIT;
        else if (c->state == TCP_FIN_WAIT_1) c->state = TCP_CLOSING;
        else if (c->state == TCP_FIN_WAIT_2) { c->state = TCP_TIME_WAIT; c->deadline = global_ticks + TIME_WAIT_TICKS; }
    }
    if (c->state != TCP_CLOSED) {
        if (length > 0 || (flags & TCP_FIN)) { send_flags(c, TCP_ACK, c->snd_nxt); wake(c); }
        output(c);                                              // Może okno się otworzyło i da się wysłać więcej
    }
    spin_unlock(&tcp_lock);
    netbuf_free(buffer);
}

// Upływ czasu: koniec "żałoby" po zamknięciu i połączenia, które utknęły w pół uścisku dłoni
static void tcp_tick(void) {
    spin_lock(&tcp_lock);
    for (int i = 0; i < MAX_CONNECTIONS; i++) {
        TcpConnection* c = &connections[i];
        if ((c->state == TCP_TIME_WAIT || c->state == TCP_SYN_SENT || c->state == TCP_SYN_RECEIVED) && (int)(global_ticks - c->deadline) >= 0)
            drop(c, c->state != TCP_TIME_WAIT);
    }
    spin_unlock(&tcp_lock);
}

// =====================================================================
// INTERFEJS DLA WĄTKÓW JĄDRA
// =====================================================================
TcpConnection* tcp_connect(unsigned int ip, unsigned short port, unsigned int timeout_ticks) {
    spin_lock(&tcp_lock);
    TcpConnection* c = allocate();
    if (c == 0) { spin_unlock(&tcp_lock); return 0; }
    c->owned = 1;
    c->state = TCP_SYN_SENT;
    c->remote_ip = ip; c->remote_port = port;
    c->local_port = next_port++;
    if (next_port == 0) next_port = 49152;
    c->iss = new_iss(); c->snd_una = c->iss; c->snd_nxt = c->iss + 1;
    c->deadline = global_ticks + timeout_ticks;
    send_flags(c, TCP_SYN, c->iss);                             // Pierwszy krok uścisku dłoni
    while (c->state == TCP_SYN_SENT) wait_for_event(c);
    if (c->state != TCP_ESTABLISHED) { c->owned = 0; c = 0; }
    spin_unlock(&tcp_lock);
    return c;
}

TcpConnection* tcp_listen(unsigned short port) {
    spin_lock(&tcp_lock);
    TcpConnection* c = allocate();
    if (c != 0) { c->owned = 1; c->state = TCP_LISTEN; c->local_port = port; }
    spin_unlock(&tcp_lock);
    return c;
}

TcpConnection* tcp_accept(TcpConnection* listener) {
    spin_lock(&tcp_lock);
    while (listener->backlog_count == 0) wait_for_event(listener);
    TcpConnection* c = listener->backlog[0];
    for (int i = 1; i < listener->backlog_count; i++) listener->backlog[i - 1] = listener->backlog[i];
    listener->backlog_count--;
    spin_unlock(&tcp_lock);
    return c;
}

// Dopisuje dane do bufora nadawczego. Gdy bufor jest pełny, czeka, aż potwierdzenia zrobią miejsce.
int tcp_send(TcpConnection* c, const void* data, int length) {
    const unsigned char* bytes = (const unsigned char*)data;
    int done = 0;
    spin_lock(&tcp_lock);
    while (done < length) {
        if (c->reset || c->fin_wanted || (c->state != TCP_ESTABLISHED && c->state != TCP_CLOSE_WAIT)) { spin_unlock(&tcp_lock); return done > 0 ? done : -1; }
        int room = BUFFER_SIZE - c->send_length;
        if (room == 0) { wait_for_event(c); continue; }
        int part = length - done < room ? length - done : room;
        for (int i = 0; i < part; i++) c->send_buffer[(c->send_start + c->send_length + i) % BUFFER_SIZE] = bytes[done + i];
        c->send_length += part;
        done += part;
        output(c);
    }
    spin_unlock(&tcp_lock);
    return done;
}

int tcp_receive(TcpConnection* c, void* buffer, int capacity, unsigned int timeout_ticks) {
    unsigned char* bytes = (unsigned char*)buffer;
    unsigned int give_up = global_ticks + timeout_ticks;
    spin_lock(&tcp_lock);
    while (c->receive_length == 0) {
        if (c->reset) { spin_unlock(&tcp_lock); return -1; }
        if (c->fin_received || c->state == TCP_CLOSED) { spin_unlock(&tcp_lock); return 0; }
        if (timeout_ticks != 0 && (int)(global_ticks - give_up) >= 0) { spin_unlock(&tcp_lock); return -2; }
        if (timeout_ticks != 0) {                               // Czekanie z ograniczeniem: zaglądamy co 50 ms
            spin_unlock(&tcp_lock);
            task_sleep(5);
            spin_lock(&tcp_lock);
        } else wait_for_event(c);
    }
    int was_full = (c->receive_length == BUFFER_SIZE);
    int count = c->receive_length < capacity ? c->receive_length : capacity;
    for (int i = 0; i < count; i++) bytes[i] = c->receive_buffer[(c->receive_start + i) % BUFFER_SIZE];
    c->receive_start = (c->receive_start + count) % BUFFER_SIZE;
    c->receive_length -= count;
    // Jeśli bufor był pełny, druga strona widziała okno równe zero i czeka. Mówimy jej, że jest miejsce.
    if (was_full && c->state != TCP_CLOSED) send_flags(c, TCP_ACK, c->snd_nxt);
    spin_unlock(&tcp_lock);
    return count;
}

void tcp_close(TcpConnection* c) {
    spin_lock(&tcp_lock);
    if (c->state == TCP_LISTEN) {
        c->state = TCP_CLOSED;
    } else if (c->state == TCP_ESTABLISHED || c->state == TCP_CLOSE_WAIT) {
        c->fin_wanted = 1;
        output(c);                                              // FIN pójdzie, gdy tylko bufor nadawczy się opróżni
    } else if (c->state == TCP_SYN_SENT || c->state == TCP_SYN_RECEIVED) {
        c->state = TCP_CLOSED;
    }
    c->owned = 0;                                               // Program już nie zajrzy do tej struktury
    spin_unlock(&tcp_lock);
}

void tcp_report(void) {
    char text[16];
    kprintf("[%u] TCP: segmentów odebranych %u, wysłanych %u, błędnych %u; RST wysłanych %u, odebranych %u; nie po kolei %u\n",
            global_ticks, segments_in, segments_out, bad_segments, resets_sent, resets_received, out_of_order);
    kprintf("      połączeń nawiązanych: przez nas %u, do nas %u\n", opened_active, opened_passive);
    for (int i = 0; i < MAX_CONNECTIONS; i++) {
        TcpConnection* c = &connections[i];
        if (c->state == TCP_CLOSED) continue;
        if (c->state == TCP_LISTEN) { kprintf("      port %u: LISTEN, czekających połączeń %d\n", c->local_port, c->backlog_count); continue; }
        kprintf("      port %u <-> %s:%u: %s; wysłane %u, potwierdzone %u, odebrane %u; w buforach: do wysłania %d, do odczytu %d\n",
                c->local_port, ip_text(c->remote_ip, text), c->remote_port, state_names[c->state], c->snd_nxt - c->iss - 1,
                c->snd_una - c->iss - 1, c->rcv_nxt - c->irs - 1, c->send_length, c->receive_length);
    }
}

void tcp_init(void) {
    for (int i = 0; i < MAX_CONNECTIONS; i++) sem_init(&connections[i].event, 0);
    ip_register(IP_PROTOCOL_TCP, tcp_input, "TCP");
    net_timer_register(tcp_tick);
}
