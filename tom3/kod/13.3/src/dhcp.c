// --- PLIK: src/dhcp.c ---
// DHCP: komputer bez adresu woła "czy ktoś mi go przydzieli?" i w czterech wiadomościach dostaje
// adres, maskę, bramę i serwer nazw. Pierwsza w tej książce porządna MASZYNA STANÓW.

#include "udp.h"
#include "sync.h"
#include "timer.h"
#include "kprintf.h"

#define DHCP_CLIENT_PORT 68
#define DHCP_SERVER_PORT 67
#define DHCP_MAGIC 0x63825363u          // "Magiczne ciasteczko": znak, że po nagłówku BOOTP idą opcje DHCP
#define BOOTP_HEADER 236                // Stała część wiadomości, odziedziczona po protokole BOOTP z 1985 roku

// Rodzaje wiadomości (opcja 53)
enum { DHCP_DISCOVER = 1, DHCP_OFFER = 2, DHCP_REQUEST = 3, DHCP_ACK = 5, DHCP_NAK = 6 };

// STANY. W każdej chwili jesteśmy w dokładnie jednym; każda wiadomość i każdy upływ czasu
// znaczy co innego zależnie od stanu.
enum {
    DHCP_OFF = 0,       // Wyłączony (ustawienia ręczne)
    DHCP_SELECTING,     // Wysłaliśmy DISCOVER, czekamy na ofertę
    DHCP_REQUESTING,    // Dostaliśmy ofertę, wysłaliśmy REQUEST, czekamy na potwierdzenie
    DHCP_BOUND,         // Mamy adres; czekamy do połowy czasu dzierżawy
    DHCP_RENEWING,      // Prosimy ten sam serwer o przedłużenie
    DHCP_FALLBACK       // Nikt nie odpowiedział: adres wybrany samodzielnie
};
static const char* state_names[] = { "wyłączony", "szukam serwera", "proszę o adres", "adres przydzielony", "przedłużam dzierżawę", "adres własny (bez serwera)" };

static int state = DHCP_OFF;
static unsigned int xid;                // Numer rozmowy: po nim poznajemy odpowiedzi na NASZE pytania
static unsigned int deadline;           // Kiedy stracimy cierpliwość (tyknięcia zegara)
static int attempts;
static unsigned int offered_ip, server_ip, lease_seconds, bound_at;
static unsigned int offer_mask, offer_gateway, offer_dns;
static unsigned int discovers = 0, requests = 0, offers = 0, acks = 0, naks = 0, ignored = 0;
static Spinlock dhcp_lock = SPINLOCK_INIT;
unsigned int net_dns = 0;

#define RETRY_TICKS 200                 // Pierwsze ponowienie po 2 s, każde następne po dwa razy dłuższym czasie
#define MAX_ATTEMPTS 4

static void send_message(int kind) {
    NetBuf* buffer = netbuf_alloc();
    if (buffer == 0) return;
    unsigned char* m = netbuf_put(buffer, BOOTP_HEADER + 4 + 64);
    for (int i = 0; i < BOOTP_HEADER + 4 + 64; i++) m[i] = 0;
    m[0] = 1;                           // Operacja: 1 = pytanie klienta
    m[1] = 1;                           // Rodzaj sprzętu: Ethernet
    m[2] = 6;                           // Długość adresu sprzętowego
    put32(m + 4, xid);
    // Bit "odpowiedz do wszystkich": nie mamy jeszcze adresu, więc odpowiedzi wysłanej wprost do nas
    // nasza warstwa IP by nie przyjęła.
    put16(m + 10, 0x8000);
    if (kind == DHCP_REQUEST && state == DHCP_RENEWING) { put32(m + 12, net_ip); put16(m + 10, 0); }   // Przy przedłużaniu adres już mamy
    for (int i = 0; i < 6; i++) m[28 + i] = my_mac[i];
    put32(m + BOOTP_HEADER, DHCP_MAGIC);

    // OPCJE: ciąg trójek "numer, długość, wartość" - znany nam układ. Kończy go opcja 255.
    unsigned char* o = m + BOOTP_HEADER + 4;
    *o++ = 53; *o++ = 1; *o++ = (unsigned char)kind;                    // 53: rodzaj wiadomości
    if (kind == DHCP_REQUEST && state != DHCP_RENEWING) {
        *o++ = 50; *o++ = 4; put32(o, offered_ip); o += 4;              // 50: o ten adres proszę
        *o++ = 54; *o++ = 4; put32(o, server_ip); o += 4;               // 54: tego serwera ofertę wybieram
    }
    *o++ = 55; *o++ = 4; *o++ = 1; *o++ = 3; *o++ = 6; *o++ = 51;       // 55: chcę znać maskę, bramę, serwer nazw, czas dzierżawy
    *o++ = 255;

    if (kind == DHCP_DISCOVER) discovers++; else requests++;
    // Przedłużenie idzie wprost do serwera, z naszego adresu. Wszystko inne - do wszystkich i z adresu 0.0.0.0:
    // kto dopiero prosi o adres, nie może się żadnym przedstawiać (nawet jeśli chwilowo używa adresu własnego).
    if (state == DHCP_RENEWING) udp_send(buffer, server_ip, DHCP_CLIENT_PORT, DHCP_SERVER_PORT);
    else udp_send_from(buffer, 0, IP_BROADCAST, DHCP_CLIENT_PORT, DHCP_SERVER_PORT);
}

static void start_discover(void) {
    xid = (global_ticks << 12) ^ ((unsigned int)my_mac[3] << 16 | (unsigned int)my_mac[4] << 8 | my_mac[5]) ^ 0xAE000000u;
    state = DHCP_SELECTING;
    attempts = 1;
    deadline = global_ticks + RETRY_TICKS;
}

// Nikt nie odpowiedział. Zamiast zostać bez sieci, wybieramy adres z zakresu 169.254.x.y,
// przeznaczonego właśnie do tego ("adresy łącza lokalnego"). Dwa ostatnie bajty bierzemy z adresu MAC.
// Uproszczenie: prawdziwy standard każe jeszcze sprawdzić pytaniem ARP, czy adres jest wolny.
static void use_fallback(void) {
    unsigned int low = my_mac[5], high = my_mac[4];
    if (high == 0) high = 1;            // 169.254.0.x i 169.254.255.x są zarezerwowane
    if (high == 255) high = 254;
    unsigned int address = IP_ADDRESS(169, 254, high, low);
    int already = (net_ip == address);  // Kolejna nieudana próba znalezienia serwera: adres zostaje ten sam
    net_ip = address;
    net_mask = IP_ADDRESS(255, 255, 0, 0);
    net_gateway = 0;
    net_dns = 0;
    state = DHCP_FALLBACK;
    deadline = global_ticks + 6000;     // Za minutę spróbujemy znaleźć serwer jeszcze raz
    char a[16];
    if (!already) kprintf("[%u] DHCP: nikt nie odpowiada - biorę adres własny %s (tylko do rozmów z sąsiadami)\n", global_ticks, ip_text(net_ip, a));
}

// Odbiór. Wiadomość przyszła na port 68 - ale czy jest odpowiedzią na NASZE pytanie?
static void dhcp_input(NetBuf* buffer, unsigned int source_ip, unsigned short source_port) {
    (void)source_ip;
    const unsigned char* m = buffer->data;
    int length = buffer->length, kind = 0;
    unsigned int mask = 0, gateway = 0, dns = 0, lease = 0, server = 0;

    int ours = length >= BOOTP_HEADER + 4 && source_port == DHCP_SERVER_PORT && m[0] == 2 && get32(m + 4) == xid && get32(m + BOOTP_HEADER) == DHCP_MAGIC;
    for (int i = 0; ours && i < 6; i++) if (m[28 + i] != my_mac[i]) ours = 0;
    if (ours) {
        // Opcje: idziemy trójka po trójce, pilnując, by żadna nie wystawała poza wiadomość
        int at = BOOTP_HEADER + 4;
        while (at < length && m[at] != 255) {
            if (m[at] == 0) { at++; continue; }                         // Opcja 0: wypełniacz bez długości
            if (at + 2 > length || at + 2 + m[at + 1] > length) { ours = 0; break; }
            int code = m[at], size = m[at + 1];
            const unsigned char* value = m + at + 2;
            if (code == 53 && size == 1) kind = value[0];
            if (code == 1 && size == 4) mask = get32(value);
            if (code == 3 && size >= 4) gateway = get32(value);         // Bram i serwerów nazw może być kilka: bierzemy pierwszy
            if (code == 6 && size >= 4) dns = get32(value);
            if (code == 51 && size == 4) lease = get32(value);
            if (code == 54 && size == 4) server = get32(value);
            at += 2 + size;
        }
    }
    unsigned int your_ip = ours ? get32(m + 16) : 0;
    netbuf_free(buffer);
    if (!ours) { ignored++; return; }

    char a[16], b[16], c[16], d[16], e[16];
    int send_request = 0;
    spin_lock(&dhcp_lock);
    if (state == DHCP_SELECTING && kind == DHCP_OFFER && your_ip != 0 && server != 0) {
        // Pierwsza oferta wygrywa. Jeszcze nic nie mamy: trzeba o ten adres oficjalnie POPROSIĆ.
        offers++;
        offered_ip = your_ip; server_ip = server;
        state = DHCP_REQUESTING;
        attempts = 1;
        deadline = global_ticks + RETRY_TICKS;
        send_request = 1;
    } else if ((state == DHCP_REQUESTING || state == DHCP_RENEWING) && kind == DHCP_ACK) {
        acks++;
        net_ip = your_ip;
        if (mask != 0) net_mask = mask;
        net_gateway = gateway;
        net_dns = dns;
        lease_seconds = lease != 0 ? lease : 3600;
        bound_at = global_ticks;
        offer_mask = net_mask; offer_gateway = gateway; offer_dns = dns;
        int renewed = (state == DHCP_RENEWING);
        state = DHCP_BOUND;
        deadline = global_ticks + (lease_seconds / 2) * 100;            // W połowie dzierżawy poprosimy o przedłużenie
        spin_unlock(&dhcp_lock);
        kprintf("[%u] DHCP: %s %s, maska %s, brama %s, serwer nazw %s; dzierżawa %u s od serwera %s\n", global_ticks,
                renewed ? "przedłużono adres" : "adres", ip_text(net_ip, a), ip_text(net_mask, b), ip_text(gateway, c), ip_text(dns, d),
                lease_seconds, ip_text(server_ip, e));
        return;
    } else if ((state == DHCP_REQUESTING || state == DHCP_RENEWING) && kind == DHCP_NAK) {
        // Serwer odmówił (na przykład adres w międzyczasie dostał ktoś inny): wszystko od początku
        naks++;
        if (state == DHCP_RENEWING) net_ip = 0;
        start_discover();
        spin_unlock(&dhcp_lock);
        kprintf("[%u] DHCP: serwer odmówił - zaczynam od nowa\n", global_ticks);
        send_message(DHCP_DISCOVER);
        return;
    } else {
        ignored++;                      // Poprawna wiadomość, ale nie na ten stan (np. druga oferta)
    }
    spin_unlock(&dhcp_lock);
    if (send_request) {
        kprintf("[%u] DHCP: oferta %s od serwera %s - proszę o ten adres\n", global_ticks, ip_text(offered_ip, a), ip_text(server_ip, b));
        send_message(DHCP_REQUEST);
    }
}

// Upływ czasu (co 100 ms z wątku zegarmistrza). Druga połowa maszyny stanów.
static void dhcp_tick(void) {
    int action = 0;                     // 1 = wyślij DISCOVER, 2 = wyślij REQUEST
    spin_lock(&dhcp_lock);
    if (state != DHCP_OFF && (int)(global_ticks - deadline) >= 0) {
        switch (state) {
            case DHCP_SELECTING:
            case DHCP_REQUESTING:
                if (attempts < MAX_ATTEMPTS) {
                    deadline = global_ticks + (RETRY_TICKS << attempts);    // 2 s, 4 s, 8 s...
                    attempts++;
                    action = (state == DHCP_SELECTING) ? 1 : 2;
                } else if (state == DHCP_REQUESTING) {
                    start_discover(); action = 1;                       // Serwer zamilkł po ofercie: od nowa
                } else {
                    use_fallback();
                }
                break;
            case DHCP_BOUND:
                state = DHCP_RENEWING;
                attempts = 1;
                deadline = global_ticks + RETRY_TICKS;
                action = 2;
                break;
            case DHCP_RENEWING:
                if (attempts < MAX_ATTEMPTS && (global_ticks - bound_at) / 100 < lease_seconds) {
                    deadline = global_ticks + (RETRY_TICKS << attempts);
                    attempts++;
                    action = 2;
                } else {
                    // Dzierżawa wygasła albo serwer milczy: adresu nie wolno dłużej używać
                    net_ip = 0;
                    start_discover(); action = 1;
                }
                break;
            case DHCP_FALLBACK:
                // Minęła minuta z adresem własnym: pytamy o serwer jeszcze raz - ale adresu NIE porzucamy.
                // Pierwsza wersja zerowała go na czas szukania i gra co minutę znikała sąsiadom z lobby na pół minuty.
                start_discover(); action = 1;
                break;
        }
    }
    spin_unlock(&dhcp_lock);
    if (action == 1) send_message(DHCP_DISCOVER);
    if (action == 2) send_message(DHCP_REQUEST);
}

void dhcp_restart(void) {
    spin_lock(&dhcp_lock);
    net_ip = 0; net_gateway = 0; net_dns = 0;
    start_discover();
    spin_unlock(&dhcp_lock);
    kprintf("[%u] DHCP: szukam serwera (numer rozmowy 0x%08x)\n", global_ticks, xid);
    send_message(DHCP_DISCOVER);
}

void dhcp_stop(void) {
    spin_lock(&dhcp_lock);
    state = DHCP_OFF;
    spin_unlock(&dhcp_lock);
}

void dhcp_report(void) {
    char a[16];
    kprintf("      DHCP: stan \"%s\"; wysłano DISCOVER %u, REQUEST %u; odebrano ofert %u, potwierdzeń %u, odmów %u, pominięto %u\n",
            state_names[state], discovers, requests, offers, acks, naks, ignored);
    if (state == DHCP_BOUND || state == DHCP_RENEWING)
        kprintf("        serwer %s, dzierżawa %u s, minęło %u s, przedłużenie za %d s\n", ip_text(server_ip, a), lease_seconds,
                (global_ticks - bound_at) / 100, (int)(deadline - global_ticks) / 100);
}

void dhcp_init(int enabled) {
    udp_bind(DHCP_CLIENT_PORT, dhcp_input, "klient DHCP");
    net_timer_register(dhcp_tick);
    if (!enabled || !siec_gotowa) {
        if (siec_gotowa) kprintf("DHCP: wyłączony parametrem startowym - zostają ustawienia wpisane na stałe\n");
        return;
    }
    dhcp_restart();
}
