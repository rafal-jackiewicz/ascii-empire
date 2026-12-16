// --- PLIK: src/net.c ---
// Poczta Królewska: pula buforów, wątek poczmistrza i warstwa Ethernet

#include "net.h"
#include "sync.h"
#include "task.h"
#include "timer.h"
#include "kprintf.h"
#include "heap.h"
#include "ip.h"
#include "udp.h"
#include "tcp.h"
#include "dns.h"

// =====================================================================
// 1. PULA BUFORÓW
// Pakiety przychodzą w przerwaniach i odchodzą z kilku wątków naraz. Zamiast prosić stertę
// o pamięć dla każdego pakietu (wolno, a w przerwaniu wręcz nie wolno), przydzielamy bufory
// RAZ, przy starcie, i trzymamy wolne na liście. Wzięcie i oddanie bufora to dwie linie.
// =====================================================================
#define POOL_SIZE 64

static NetBuf* free_list = 0;
static Spinlock pool_lock = SPINLOCK_INIT;
static int pool_free = 0, pool_lowest = POOL_SIZE;
static unsigned int pool_exhausted = 0;

NetBuf* netbuf_alloc(void) {
    spin_lock(&pool_lock);
    NetBuf* buffer = free_list;
    if (buffer != 0) {
        free_list = buffer->next;
        pool_free--;
        if (pool_free < pool_lowest) pool_lowest = pool_free;
    } else {
        pool_exhausted++;
    }
    spin_unlock(&pool_lock);
    if (buffer == 0) return 0;
    buffer->next = 0;
    buffer->data = buffer->storage + NET_HEADROOM;      // Pusty pakiet, z zapasem na nagłówki z przodu
    buffer->length = 0;
    return buffer;
}

void netbuf_free(NetBuf* buffer) {
    if (buffer == 0) return;
    spin_lock(&pool_lock);
    buffer->next = free_list;
    free_list = buffer;
    pool_free++;
    spin_unlock(&pool_lock);
}

// Miejsce na końcu: tu trafiają dane. Zwraca adres dopisanego kawałka albo 0, gdy się nie mieści.
unsigned char* netbuf_put(NetBuf* buffer, int bytes) {
    unsigned char* end = buffer->data + buffer->length;
    if (bytes < 0 || end + bytes > buffer->storage + NET_BUFFER_SIZE) return 0;
    buffer->length += bytes;
    return end;
}

// Miejsce z przodu: tu warstwa niższa dokleja swój nagłówek. Początek pakietu cofa się w zapas.
unsigned char* netbuf_push(NetBuf* buffer, int bytes) {
    if (bytes < 0 || buffer->data - bytes < buffer->storage) return 0;
    buffer->data -= bytes;
    buffer->length += bytes;
    return buffer->data;
}

// Zdjęcie nagłówka przy odbiorze: początek pakietu przesuwa się w głąb.
// Zwraca adres zdjętego nagłówka albo 0, jeśli pakiet jest krótszy niż nagłówek.
unsigned char* netbuf_pull(NetBuf* buffer, int bytes) {
    if (bytes < 0 || bytes > buffer->length) return 0;
    unsigned char* header = buffer->data;
    buffer->data += bytes;
    buffer->length -= bytes;
    return header;
}

// =====================================================================
// 2. KARTA I WĄTEK POCZMISTRZA
// Przerwanie karty robi minimum: podnosi semafor. Ramki z karty wybiera i przez warstwy
// przeprowadza osobny wątek - może przy tym brać blokady, czekać i pisać do dziennika,
// czego procedurze przerwania nie wolno.
// =====================================================================
static NetDevice* device = 0;
static void test_input(NetBuf* buffer, const unsigned char* source_mac);
static Semaphore net_work;
static int net_started = 0;
int siec_gotowa = 0;
unsigned char my_mac[6];

static unsigned int frames_in = 0, frames_out = 0, bytes_in = 0, bytes_out = 0;
static unsigned int dropped_foreign = 0, dropped_unknown = 0, dropped_short = 0, send_failed = 0;

// CELOWE GUBIENIE RAMEK. W maszynie wirtualnej sieć jest doskonała - nic nie ginie, więc kodu
// naprawiającego straty nie byłoby czym sprawdzić. Psujemy więc sieć sami: co N-ta ramka niosąca
// segment TCP "wypada z wozu", osobno w każdym kierunku. Licznik zamiast losowania - żeby każda
// próba była taka sama i żeby ta sama ramka nigdy nie zginęła dwa razy z rzędu.
//
// Dlaczego liczymy TYLKO ramki z TCP? Pierwsza wersja liczyła wszystkie i potrafiła zawieść
// w perfidny sposób. Ruch w sieci bywa OKRESOWY: nasze ogłoszenia w lobby wychodzą co 2 sekundy,
// sieć QEMU odpowiada na każde komunikatem ICMP, a druga strona ponawia zgubiony segment TCP
// co 12 sekund. Licznik wpadał z tym ruchem w rytm i szóstą ramką był za każdym razem ponawiany
// segment: ginął w kółko, aż połączenie się poddawało.
static int loss_every = 0;
static unsigned int loss_in_count = 0, loss_out_count = 0, lost_in = 0, lost_out = 0;

// Czy ta ramka niesie segment TCP? Rodzaj 0x0800 (IPv4) w nagłówku Ethernet i numer protokołu 6
// w dziesiątym bajcie nagłówka IP.
static int carries_tcp(const unsigned char* frame, int length) {
    return length >= 34 && frame[12] == 0x08 && frame[13] == 0x00 && frame[23] == 6;
}

void net_set_loss(int every) {
    loss_every = every;
    loss_in_count = loss_out_count = 0;
    if (every > 0) kprintf("[%u] Poczta: od teraz ginie co %d. ramka z segmentem TCP, w każdą stronę\n", global_ticks, every);
    else kprintf("[%u] Poczta: sieć znów niczego nie gubi (zginęło: przychodzących %u, wychodzących %u)\n", global_ticks, lost_in, lost_out);
}

void net_wake(void) { if (net_started) sem_up(&net_work); }

static void postmaster_thread(void* arg) {
    (void)arg;
    for (;;) {
        sem_down(&net_work);            // Śpimy, dopóki karta nie zgłosi roboty
        if (device != 0) device->poll();
    }
}

// ZEGARMISTRZ SIECI. Protokoły potrzebują upływu czasu: ponowić pytanie, wyrzucić stary wpis,
// wysłać jeszcze raz to, na co nie przyszło potwierdzenie. Jeden wątek budzi się co 100 ms
// i obchodzi wszystkich, którzy się zapisali.
#define MAX_TIMERS 8
static void (*timers[MAX_TIMERS])(void);
static int timer_count = 0;

void net_timer_register(void (*function)(void)) {
    if (timer_count < MAX_TIMERS) timers[timer_count++] = function;
}

static void timer_thread(void* arg) {
    (void)arg;
    for (;;) {
        task_sleep(10);
        for (int i = 0; i < timer_count; i++) timers[i]();
    }
}

void net_register_device(NetDevice* new_device) {
    device = new_device;
    for (int i = 0; i < 6; i++) my_mac[i] = device->mac[i];
    siec_gotowa = 1;
}

void net_init(void) {
    // Bufory bierzemy ze sterty raz, na zawsze
    for (int i = 0; i < POOL_SIZE; i++) {
        NetBuf* buffer = (NetBuf*)malloc(sizeof(NetBuf));
        if (buffer == 0) break;
        buffer->next = free_list;
        free_list = buffer;
        pool_free++;
    }
    pool_lowest = pool_free;
    sem_init(&net_work, 0);
    eth_register(ETH_TYPE_TEST, test_input, "ramka próbna");
    task_create("poczmistrz", postmaster_thread, 0);
    task_create("zegarmistrz sieci", timer_thread, 0);
    net_started = 1;
    kprintf("Poczta: pula %d buforów po %d bajtów, wątek poczmistrza czeka na ramki\n", pool_free, NET_BUFFER_SIZE);
}

// =====================================================================
// 3. ETHERNET
// =====================================================================
const unsigned char eth_broadcast[6] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };

#define MAX_HANDLERS 8
static struct { unsigned short ethertype; EthHandler handler; const char* name; unsigned int count; } handlers[MAX_HANDLERS];
static int handler_count = 0;

void eth_register(unsigned short ethertype, EthHandler handler, const char* name) {
    if (handler_count == MAX_HANDLERS) return;
    handlers[handler_count].ethertype = ethertype;
    handlers[handler_count].handler = handler;
    handlers[handler_count].name = name;
    handlers[handler_count].count = 0;
    handler_count++;
}

static int same_mac(const unsigned char* a, const unsigned char* b) {
    for (int i = 0; i < 6; i++) if (a[i] != b[i]) return 0;
    return 1;
}

// ODBIÓR: sterownik podaje ramkę prosto z pamięci karty. Kopiujemy ją do bufora z puli
// (pamięć karty musi natychmiast wrócić do obiegu), sprawdzamy adresata i oddajemy
// zawartość temu, kto zgłosił się po ten rodzaj ramek.
void net_receive(const unsigned char* frame, int length) {
    frames_in++;
    bytes_in += (unsigned int)length;
    if (loss_every > 0 && carries_tcp(frame, length) && ++loss_in_count % (unsigned int)loss_every == 0) { lost_in++; return; }
    if (length < ETH_HEADER || length > ETH_MAX_FRAME) { dropped_short++; return; }

    // Adresat: my, wszyscy (rozgłoszenie) albo nikt, kto nas obchodzi. Karta zwykle odsiewa
    // obce ramki sama, ale nie zakładamy tego - w trybie nasłuchu przepuszcza wszystko.
    if (!same_mac(frame, my_mac) && !same_mac(frame, eth_broadcast)) { dropped_foreign++; return; }

    NetBuf* buffer = netbuf_alloc();
    if (buffer == 0) return;                            // Pula pusta: pakiet przepada (policzone w puli)
    unsigned char* place = netbuf_put(buffer, length);
    for (int i = 0; i < length; i++) place[i] = frame[i];

    unsigned char* header = netbuf_pull(buffer, ETH_HEADER);            // Zdejmujemy kopertę Ethernet
    unsigned short ethertype = (unsigned short)((header[12] << 8) | header[13]);
    for (int i = 0; i < handler_count; i++) {
        if (handlers[i].ethertype == ethertype) {
            handlers[i].count++;
            handlers[i].handler(buffer, header + 6);    // Bufor przechodzi na własność odbiorcy
            return;
        }
    }
    dropped_unknown++;
    netbuf_free(buffer);
}

// WYSYŁANIE: doklejamy 14 bajtów z przodu, a krótką ramkę uzupełniamy zerami do 60 bajtów.
// Krótszych ramek standard zabrania - na dawnym wspólnym kablu kolizji w krótszej ramce
// nie dałoby się wykryć, a wymóg pozostał.
int eth_send(NetBuf* buffer, const unsigned char* destination_mac, unsigned short ethertype) {
    unsigned char* header = (device != 0) ? netbuf_push(buffer, ETH_HEADER) : 0;
    if (header == 0 || buffer->length > ETH_MAX_FRAME) { send_failed++; netbuf_free(buffer); return 0; }
    for (int i = 0; i < 6; i++) { header[i] = destination_mac[i]; header[6 + i] = my_mac[i]; }
    header[12] = (unsigned char)(ethertype >> 8);       // Rodzaj zawartości - najstarszy bajt pierwszy
    header[13] = (unsigned char)ethertype;
    while (buffer->length < ETH_MIN_FRAME) *netbuf_put(buffer, 1) = 0;

    if (loss_every > 0 && carries_tcp(buffer->data, buffer->length) && ++loss_out_count % (unsigned int)loss_every == 0) {
        lost_out++;                                         // Udajemy, że wysłaliśmy - jak sieć, która zgubiła ramkę po drodze
        netbuf_free(buffer);
        return 1;
    }
    int sent = device->send(buffer->data, buffer->length);
    if (sent) { frames_out++; bytes_out += (unsigned int)buffer->length; } else send_failed++;
    netbuf_free(buffer);                                // Karta skopiowała ramkę do swojej pamięci
    return sent;
}

// =====================================================================
// 4. RAMKA PRÓBNA: najprostszy możliwy "protokół" - sam tekst w ramce do wszystkich
// =====================================================================
static unsigned int test_number = 0;

void net_test_frame(void) {
    if (!siec_gotowa) { kprintf("[%u] Poczta: brak karty sieciowej\n", global_ticks); return; }
    NetBuf* buffer = netbuf_alloc();
    if (buffer == 0) return;
    char text[64];
    int length = ksnprintf(text, sizeof(text), "ASCII Empire: ramka probna nr %u", ++test_number);
    unsigned char* place = netbuf_put(buffer, length);
    for (int i = 0; i < length; i++) place[i] = (unsigned char)text[i];
    int sent = eth_send(buffer, eth_broadcast, ETH_TYPE_TEST);
    kprintf("[%u] Poczta: ramka próbna nr %u %s (%d bajtów tekstu, rodzaj 0x%04x, do wszystkich)\n",
            global_ticks, test_number, sent ? "wysłana" : "NIE wysłana", length, ETH_TYPE_TEST);
}

static void test_input(NetBuf* buffer, const unsigned char* source_mac) {
    char text[64];
    int length = buffer->length < 63 ? buffer->length : 63, i;
    for (i = 0; i < length && buffer->data[i] >= 32 && buffer->data[i] < 127; i++) text[i] = (char)buffer->data[i];
    text[i] = 0;                                        // Tylko drukowalne znaki: to dane z sieci, nie nasze
    kprintf("[%u] Poczta: ramka próbna od %02x:%02x:%02x:%02x:%02x:%02x: \"%s\"\n", global_ticks,
            source_mac[0], source_mac[1], source_mac[2], source_mac[3], source_mac[4], source_mac[5], text);
    netbuf_free(buffer);
}

void net_report(void) {
    if (!siec_gotowa) { kprintf("[%u] Poczta: brak karty sieciowej (uruchom QEMU z -device e1000)\n", global_ticks); return; }
    kprintf("[%u] Poczta: karta \"%s\", adres %02x:%02x:%02x:%02x:%02x:%02x, kabel %s\n", global_ticks, device->name,
            my_mac[0], my_mac[1], my_mac[2], my_mac[3], my_mac[4], my_mac[5], device->link_up() ? "podłączony" : "ODŁĄCZONY");
    kprintf("      odebrano %u ramek (%u bajtów), wysłano %u (%u bajtów)\n", frames_in, bytes_in, frames_out, bytes_out);
    kprintf("      odrzucono: nie do nas %u, nieznany rodzaj %u, zła długość %u; nieudanych wysłań %u\n",
            dropped_foreign, dropped_unknown, dropped_short, send_failed);
    if (loss_every > 0 || lost_in + lost_out > 0) kprintf("      celowo zgubione: przychodzących %u, wychodzących %u (teraz: co %d. ramka TCP)\n", lost_in, lost_out, loss_every);
    kprintf("      bufory: wolnych %d z %d, najmniej było %d, zabrakło %u razy\n", pool_free, POOL_SIZE, pool_lowest, pool_exhausted);
    for (int i = 0; i < handler_count; i++)
        kprintf("      rodzaj 0x%04x (%s): %u ramek\n", handlers[i].ethertype, handlers[i].name, handlers[i].count);
    device->report();
    ip_report();
    arp_report();
    icmp_report();
    udp_report();
    dhcp_report();
    dns_report();
    tcp_report();
}
