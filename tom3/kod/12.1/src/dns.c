// --- PLIK: src/dns.c ---
// Klient DNS. Jedno pytanie i jedna odpowiedź w datagramach UDP na port 53.
// Najciekawsza część to czytanie odpowiedzi: nazwy są w niej "skompresowane" wskaźnikami,
// a to format wymyślony w latach osiemdziesiątych (1983), w którym łatwo dać się wprowadzić w nieskończoną pętlę.

#include "dns.h"
#include "udp.h"
#include "sync.h"
#include "task.h"
#include "timer.h"
#include "kprintf.h"

#define DNS_CLIENT_PORT 53053       // Port, z którego pytamy (dowolny wolny)
#define DNS_HEADER 12
#define CACHE_ENTRIES 8
#define NAME_MAX 64
#define ATTEMPTS 3
#define WAIT_TICKS 200              // Na odpowiedź czekamy 2 sekundy, potem pytamy ponownie

static unsigned short server_port = 53;
static unsigned int server_override = 0;    // Adres wpisany rozkazem; zero = używamy tego z DHCP

// Pamięć podręczna: odpowiedzi wolno pamiętać tak długo, jak pozwala na to pole TTL
static struct { char name[NAME_MAX]; unsigned int address; unsigned int expires; int used; } cache[CACHE_ENTRIES];
static Spinlock dns_lock = SPINLOCK_INIT;
static Mutex one_question;          // Jedno pytanie naraz - prościej niż dopasowywać wiele odpowiedzi

// Pytanie, na które właśnie czekamy
static struct {
    int waiting;
    unsigned short id;
    int result;                     // 1 = jest adres, 0 = jeszcze nic, ujemne = powód odmowy
    unsigned int address, ttl;
} pending;
static unsigned int questions = 0, answers = 0, cache_hits = 0, failures = 0, malformed = 0, strangers = 0;
static unsigned short next_id = 0x4145;

static int same_name(const char* a, const char* b) {
    for (int i = 0; ; i++) {
        char x = a[i], y = b[i];
        if (x >= 'A' && x <= 'Z') x = (char)(x + 32);     // W nazwach DNS wielkość liter nie ma znaczenia
        if (y >= 'A' && y <= 'Z') y = (char)(y + 32);
        if (x != y) return 0;
        if (x == 0) return 1;
    }
}

// PRZESKAKIWANIE NAZWY w odpowiedzi. Nazwa to ciąg etykiet: bajt długości i tyle znaków; kończy ją
// długość zero. ALE: bajt zaczynający się od bitów 11 to nie długość, tylko WSKAŹNIK - "dalszy ciąg
// nazwy jest pod takim przesunięciem od początku wiadomości". Dla przeskoczenia nazwy wskaźnik jest
// jej końcem (zajmuje dwa bajty). Zwraca pozycję za nazwą albo -1, gdy nazwa wystaje poza wiadomość.
static int skip_name(const unsigned char* m, int length, int at) {
    for (int guard = 0; guard < 128; guard++) {             // Poprawna nazwa ma najwyżej 127 etykiet
        if (at >= length) return -1;
        unsigned char size = m[at];
        if (size == 0) return at + 1;
        if ((size & 0xC0) == 0xC0) return (at + 2 <= length) ? at + 2 : -1;
        if (size & 0xC0) return -1;                         // Bity 01 i 10 są zarezerwowane
        at += 1 + size;
    }
    return -1;
}

// Odpowiedź serwera (wątek poczmistrza)
static void dns_input(NetBuf* buffer, unsigned int source_ip, unsigned short source_port) {
    (void)source_ip; (void)source_port;
    const unsigned char* m = buffer->data;
    int length = buffer->length, result = 0;
    unsigned int address = 0, ttl = 0;

    spin_lock(&dns_lock);
    int ours = pending.waiting && length >= DNS_HEADER && get16(m) == pending.id && (m[2] & 0x80);     // Bit QR: to odpowiedź
    spin_unlock(&dns_lock);
    if (!ours) { strangers++; netbuf_free(buffer); return; }

    int rcode = m[3] & 0x0F, question_count = get16(m + 4), answer_count = get16(m + 6);
    if (m[2] & 0x02) result = -4;                           // Bit TC: odpowiedź ucięta (nie zmieściła się w datagramie)
    else if (rcode == 3) result = -2;                       // "Takiej nazwy nie ma"
    else if (rcode != 0) result = -3;                       // Serwer odmówił albo ma kłopoty
    else {
        int at = DNS_HEADER;
        for (int i = 0; i < question_count && at >= 0; i++) {       // Serwer odsyła nasze pytanie: przeskakujemy je
            at = skip_name(m, length, at);
            if (at >= 0) at = (at + 4 <= length) ? at + 4 : -1;     // Za nazwą: rodzaj i klasa
        }
        // ODPOWIEDZI: nazwa, rodzaj (2), klasa (2), TTL (4), długość danych (2), dane.
        // Bierzemy pierwszy rekord rodzaju A (adres IPv4). Rekordy CNAME ("to tylko inna nazwa dla...")
        // przeskakujemy: porządny serwer dołącza za nimi adres nazwy docelowej.
        for (int i = 0; i < answer_count && at >= 0 && result == 0; i++) {
            at = skip_name(m, length, at);
            if (at < 0 || at + 10 > length) { at = -1; break; }
            int type = get16(m + at), class = get16(m + at + 2), size = get16(m + at + 8);
            unsigned int record_ttl = get32(m + at + 4);
            at += 10;
            if (at + size > length) { at = -1; break; }
            if (type == 1 && class == 1 && size == 4) { address = get32(m + at); ttl = record_ttl; result = 1; }
            at += size;
        }
        if (at < 0) { result = -5; malformed++; }           // Wiadomość kłamie o swojej budowie
        else if (result == 0) result = -6;                  // Poprawna odpowiedź, ale bez adresu IPv4
    }
    netbuf_free(buffer);

    spin_lock(&dns_lock);
    if (pending.waiting) {
        pending.waiting = 0;
        pending.result = result;
        pending.address = address;
        pending.ttl = ttl;
    }
    spin_unlock(&dns_lock);
}

// PYTANIE: nagłówek 12 bajtów (numer, znaczniki, cztery liczniki) i jedno pytanie:
// nazwa pocięta na etykiety, rodzaj (1 = A) i klasa (1 = Internet).
// Zwraca 1 = wysłane, 0 = nazwa ma niepoprawny zapis, -1 = zabrakło bufora na ramkę.
static int send_question(const char* name, unsigned short id, unsigned int server) {
    NetBuf* buffer = netbuf_alloc();
    if (buffer == 0) return -1;
    unsigned char* m = netbuf_put(buffer, DNS_HEADER);
    put16(m, id);
    put16(m + 2, 0x0100);                                   // Bit RD: "poszukaj za mnie do skutku"
    put16(m + 4, 1); put16(m + 6, 0); put16(m + 8, 0); put16(m + 10, 0);
    // "www.debian.org" -> 3 'w' 'w' 'w' 6 'd' 'e' 'b' 'i' 'a' 'n' 3 'o' 'r' 'g' 0
    while (*name != 0) {
        int size = 0;
        while (name[size] != 0 && name[size] != '.') size++;
        if (size == 0 || size > 63) { netbuf_free(buffer); return 0; }      // Pusta albo za długa etykieta
        unsigned char* label = netbuf_put(buffer, 1 + size);
        label[0] = (unsigned char)size;
        for (int i = 0; i < size; i++) label[1 + i] = (unsigned char)name[i];
        name += size;
        if (*name == '.') name++;
    }
    unsigned char* tail = netbuf_put(buffer, 5);
    tail[0] = 0;
    put16(tail + 1, 1); put16(tail + 3, 1);
    udp_send(buffer, server, DNS_CLIENT_PORT, server_port);
    return 1;
}

int dns_resolve(const char* name, unsigned int* address) {
    if (ip_parse(name, address)) return 1;                  // To już jest adres - nie ma o co pytać
    int length = 0;
    while (name[length] != 0) length++;
    if (length == 0 || length >= NAME_MAX) return 0;

    spin_lock(&dns_lock);
    for (int i = 0; i < CACHE_ENTRIES; i++) {
        if (cache[i].used && (int)(cache[i].expires - global_ticks) > 0 && same_name(cache[i].name, name)) {
            *address = cache[i].address;
            cache_hits++;
            spin_unlock(&dns_lock);
            return 1;
        }
    }
    spin_unlock(&dns_lock);

    unsigned int server = server_override != 0 ? server_override : net_dns;
    if (server == 0) { kprintf("[%u] DNS: nie znam adresu serwera nazw\n", global_ticks); failures++; return 0; }

    mutex_lock(&one_question);
    int result = 0;
    for (int attempt = 0; attempt < ATTEMPTS && result == 0; attempt++) {
        spin_lock(&dns_lock);
        pending.id = next_id++;
        pending.result = 0;
        pending.waiting = 1;
        unsigned short id = pending.id;
        spin_unlock(&dns_lock);
        int sent = send_question(name, id, server);
        if (sent <= 0) { result = sent < 0 ? -8 : -7; break; }
        questions++;
        // Czekamy na odpowiedź albo na upływ czasu: zaglądamy co 50 ms
        for (int waited = 0; waited < WAIT_TICKS; waited += 5) {
            spin_lock(&dns_lock);
            int done = !pending.waiting;
            spin_unlock(&dns_lock);
            if (done) break;
            task_sleep(5);
        }
        spin_lock(&dns_lock);
        if (pending.waiting) pending.waiting = 0;           // Cisza: następna próba dostanie nowy numer
        else result = pending.result;
        spin_unlock(&dns_lock);
    }

    if (result == 1) {
        answers++;
        *address = pending.address;
        unsigned int ttl = pending.ttl > 3600 ? 3600 : pending.ttl;     // Nie pamiętamy niczego dłużej niż godzinę
        spin_lock(&dns_lock);
        int slot = 0;
        for (int i = 0; i < CACHE_ENTRIES; i++) {
            if (!cache[i].used || (int)(cache[i].expires - global_ticks) <= 0) { slot = i; break; }
            if ((int)(cache[i].expires - cache[slot].expires) < 0) slot = i;
        }
        for (int i = 0; i <= length; i++) cache[slot].name[i] = name[i];
        cache[slot].address = pending.address;
        cache[slot].expires = global_ticks + ttl * 100;
        cache[slot].used = (ttl > 0);
        spin_unlock(&dns_lock);
    } else {
        static const char* reasons[] = { "serwer nazw milczy", "", "taka nazwa nie istnieje", "serwer nazw odmówił", "odpowiedź ucięta",
                                         "odpowiedź ma błędną budowę", "nazwa nie ma adresu IPv4", "nazwa ma niepoprawny zapis",
                                         "brak wolnego bufora na pytanie" };
        failures++;
        kprintf("[%u] DNS: \"%s\" - %s\n", global_ticks, name, reasons[-result]);
    }
    mutex_unlock(&one_question);
    return result == 1;
}

// Rozkaz "dns nazwa": w osobnym wątku, bo pytanie potrafi trwać kilka sekund
static char order_name[NAME_MAX];
static volatile int order_busy = 0;

static void lookup_thread(void* arg) {
    (void)arg;
    unsigned int address, start = global_ticks;
    char text[16];
    if (dns_resolve(order_name, &address)) kprintf("[%u] DNS: %s ma adres %s (odpowiedź po %u ms)\n", global_ticks, order_name, ip_text(address, text), (global_ticks - start) * 10);
    order_busy = 0;
}

void dns_lookup_order(const char* name) {
    if (order_busy) return;
    int i = 0;
    for (; i < NAME_MAX - 1 && name[i] != 0 && name[i] != ' '; i++) order_name[i] = name[i];
    order_name[i] = 0;
    order_busy = 1;
    task_create("dns", lookup_thread, 0);
}

void dns_set_server(unsigned int ip, unsigned short port) {
    server_override = ip;
    server_port = port;
    char text[16];
    kprintf("[%u] DNS: od teraz pytam serwer %s, port %u\n", global_ticks, ip_text(ip, text), port);
}

void dns_report(void) {
    char text[16];
    kprintf("      DNS: serwer %s:%u; pytań %u, odpowiedzi z adresem %u, z pamięci podręcznej %u, niepowodzeń %u, błędnych odpowiedzi %u, obcych datagramów %u\n",
            ip_text(server_override != 0 ? server_override : net_dns, text), server_port, questions, answers, cache_hits, failures, malformed, strangers);
    for (int i = 0; i < CACHE_ENTRIES; i++)
        if (cache[i].used && (int)(cache[i].expires - global_ticks) > 0)
            kprintf("        %s -> %s (pamiętamy jeszcze %d s)\n", cache[i].name, ip_text(cache[i].address, text), (int)(cache[i].expires - global_ticks) / 100);
}

void dns_init(void) {
    mutex_init(&one_question, "pytanie DNS");
    udp_bind(DNS_CLIENT_PORT, dns_input, "klient DNS");
}
