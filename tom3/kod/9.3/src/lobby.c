// --- PLIK: src/lobby.c ---
// Lobby sieciowe. Każda gra co dwie sekundy woła do całej sieci: "tu Wódz taki-a-taki, tura 12,
// złota 150". Kto to usłyszy, dopisuje wołającego do spisu graczy. Kto milczy osiem sekund - wypada.
// Żadnego serwera, żadnej konfiguracji: gry odnajdują się same.

#include "lobby.h"
#include "udp.h"
#include "text.h"
#include "wm.h"
#include "game.h"
#include "rtc.h"
#include "sync.h"
#include "timer.h"
#include "audio.h"
#include "monitor.h"
#include "kprintf.h"

#define LOBBY_PORT   12346
#define GAME_PORT    12345
#define ANNOUNCE_EVERY 20           // Co 20 obiegów zegarmistrza sieci, czyli co 2 sekundy
#define FORGET_AFTER 800            // Gracz, który milczy 8 sekund, znika ze spisu

// OGŁOSZENIE - 38 bajtów:
//   0-3   znak rozpoznawczy "AELB"       4     wersja protokołu (1)        5     długość imienia w bajtach
//   6-29  imię (UTF-8, dopełnione zerami)   30-33 numer tury   34-37 złoto (obie liczby w porządku sieciowym)
#define ANNOUNCE_SIZE 38

typedef struct {
    int used;
    unsigned int ip;
    char name[LOBBY_NAME];
    unsigned int turn;
    int gold;
    unsigned int last_seen;
} Player;

static Player players[LOBBY_PLAYERS];
static Spinlock lobby_lock = SPINLOCK_INIT;
static char my_name[LOBBY_NAME];
static unsigned int announcements_sent = 0, announcements_received = 0, rejected = 0, no_room = 0;
static int ticks_to_announce = 10;
static Window* lobby_window = 0;

// Imię z sieci to cudzy tekst. Zanim je narysujemy albo wypiszemy, sprawdzamy dekoderem z rozdziału 4.3,
// że to poprawny UTF-8 bez znaków sterujących. Zwraca 1, jeśli imię jest w porządku.
static int name_is_clean(const unsigned char* name, int length) {
    unsigned char copy[LOBBY_NAME];
    if (length < 1 || length >= LOBBY_NAME) return 0;
    for (int i = 0; i < length; i++) copy[i] = name[i];
    copy[length] = 0;
    const unsigned char* p = copy;
    while (*p != 0) {
        unsigned int code = utf8_decode(&p);
        if (code < 32 || code == 127 || code == 0xFFFD) return 0;       // Znak sterujący albo błąd dekodowania
    }
    return p == copy + length;                                          // Zero w środku imienia też odrzucamy
}

static void announce(void) {
    if (!siec_gotowa || net_ip == 0) return;                            // Bez adresu nie mamy się czym przedstawić
    NetBuf* buffer = netbuf_alloc();
    if (buffer == 0) return;
    unsigned char* a = netbuf_put(buffer, ANNOUNCE_SIZE);
    for (int i = 0; i < ANNOUNCE_SIZE; i++) a[i] = 0;
    a[0] = 'A'; a[1] = 'E'; a[2] = 'L'; a[3] = 'B'; a[4] = 1;
    int length = 0;
    while (my_name[length] != 0) { a[6 + length] = (unsigned char)my_name[length]; length++; }
    a[5] = (unsigned char)length;
    put32(a + 30, game_turn());
    put32(a + 34, (unsigned int)gold);
    announcements_sent++;
    udp_send(buffer, IP_BROADCAST, LOBBY_PORT, LOBBY_PORT);
}

// Cudze ogłoszenie (wątek poczmistrza)
static void lobby_input(NetBuf* buffer, unsigned int source_ip, unsigned short source_port) {
    (void)source_port;
    const unsigned char* a = buffer->data;
    int ok = buffer->length >= ANNOUNCE_SIZE && a[0] == 'A' && a[1] == 'E' && a[2] == 'L' && a[3] == 'B' && a[4] == 1 &&
             source_ip != 0 && source_ip != net_ip && name_is_clean(a + 6, a[5]);
    if (!ok) { rejected++; netbuf_free(buffer); return; }

    int is_new = 0;
    char name[LOBBY_NAME];
    spin_lock(&lobby_lock);
    Player* player = 0;
    for (int i = 0; i < LOBBY_PLAYERS; i++) if (players[i].used && players[i].ip == source_ip) player = &players[i];
    if (player == 0) {
        for (int i = 0; i < LOBBY_PLAYERS && player == 0; i++) if (!players[i].used) { player = &players[i]; is_new = 1; }
    }
    if (player != 0) {
        player->used = 1;
        player->ip = source_ip;
        int i = 0;
        for (; i < a[5]; i++) player->name[i] = (char)a[6 + i];
        player->name[i] = 0;
        player->turn = get32(a + 30);
        player->gold = (int)get32(a + 34);
        player->last_seen = global_ticks;
        for (i = 0; i < LOBBY_NAME; i++) name[i] = player->name[i];
        announcements_received++;
    } else {
        no_room++;
    }
    spin_unlock(&lobby_lock);
    netbuf_free(buffer);

    if (is_new) {
        char text[16];
        kprintf("[%u] Lobby: nowy gracz \"%s\" pod adresem %s\n", global_ticks, name, ip_text(source_ip, text));
        game_message("W sieci pojawił się Wódz %s", name);
    }
}

// Co 100 ms: liczymy do ogłoszenia i wykreślamy tych, którzy zamilkli
static void lobby_tick(void) {
    if (--ticks_to_announce <= 0) { ticks_to_announce = ANNOUNCE_EVERY; announce(); }
    for (int i = 0; i < LOBBY_PLAYERS; i++) {
        char name[LOBBY_NAME];
        int gone = 0;
        spin_lock(&lobby_lock);
        if (players[i].used && global_ticks - players[i].last_seen > FORGET_AFTER) {
            players[i].used = 0;
            gone = 1;
            for (int k = 0; k < LOBBY_NAME; k++) name[k] = players[i].name[k];
        }
        spin_unlock(&lobby_lock);
        if (gone) kprintf("[%u] Lobby: gracz \"%s\" zamilkł - wykreślony ze spisu\n", global_ticks, name);
    }
}

void lobby_set_name(const char* name) {
    int length = 0;
    while (name[length] != 0 && length < LOBBY_NAME - 1) length++;
    while (length > 0 && ((unsigned char)name[length] & 0xC0) == 0x80) length--;       // Nie ucinamy w połowie znaku UTF-8
    if (!name_is_clean((const unsigned char*)name, length)) { kprintf("[%u] Lobby: takie imię się nie nadaje\n", global_ticks); return; }
    spin_lock(&lobby_lock);
    for (int i = 0; i < length; i++) my_name[i] = name[i];
    my_name[length] = 0;
    spin_unlock(&lobby_lock);
    kprintf("[%u] Lobby: od teraz przedstawiamy się jako \"%s\"\n", global_ticks, my_name);
    ticks_to_announce = 1;                                              // Nowe imię ogłaszamy od razu
}

const char* lobby_my_name(void) { return my_name; }

int lobby_count(void) {
    int count = 0;
    for (int i = 0; i < LOBBY_PLAYERS; i++) count += players[i].used;
    return count;
}

// Kopia spisu zrobiona pod blokadą: rysowanie i pisanie do dziennika odbywa się już bez niej
static int snapshot(Player* copy) {
    int count = 0;
    spin_lock(&lobby_lock);
    for (int i = 0; i < LOBBY_PLAYERS; i++) if (players[i].used) copy[count++] = players[i];
    spin_unlock(&lobby_lock);
    return count;
}

// ZŁOTO DLA KONKRETNEGO GRACZA. Tu widać, po co był cały rozdział: datagram idzie na adres IP
// jednego komputera, warstwa IP pyta przez ARP o jego adres MAC, a ramkę dostaje tylko on.
int lobby_give(int number, int amount) {
    Player copy[LOBBY_PLAYERS];
    int count = snapshot(copy);
    if (number < 1 || number > count) { game_message("Nie ma gracza o numerze %d", number); return 0; }
    if (amount <= 0 || amount > 1000 || gold < amount) { game_message("Nie masz tyle złota"); return 0; }
    NetBuf* buffer = netbuf_alloc();
    if (buffer == 0) return 0;
    unsigned char* p = netbuf_put(buffer, 12);
    for (int i = 0; i < 8; i++) p[i] = (unsigned char)"GOLD\0\0\0\0"[i];
    p[8] = (unsigned char)amount; p[9] = (unsigned char)(amount >> 8); p[10] = 0; p[11] = 0;
    udp_send(buffer, copy[number - 1].ip, GAME_PORT, GAME_PORT);
    gold_add(-amount);
    char text[16];
    kprintf("[%u] Lobby: %d sztuk złota dla \"%s\" (%s), w skarbcu zostało %d\n", global_ticks, amount, copy[number - 1].name,
            ip_text(copy[number - 1].ip, text), gold);
    game_message("Wysłano %d sztuk złota do Wodza %s", amount, copy[number - 1].name);
    sound_effect(SOUND_COIN, 500, 10);
    return 1;
}

void lobby_report(void) {
    Player copy[LOBBY_PLAYERS];
    int count = snapshot(copy);
    char text[16];
    kprintf("[%u] Lobby: jesteśmy \"%s\" (%s); graczy w sieci: %d; ogłoszeń wysłanych %u, odebranych %u, odrzuconych %u, bez miejsca %u\n",
            global_ticks, my_name, ip_text(net_ip, text), count, announcements_sent, announcements_received, rejected, no_room);
    for (int i = 0; i < count; i++)
        kprintf("      %d. \"%s\" pod adresem %s: tura %u, złota %d, słyszany %u ms temu\n", i + 1, copy[i].name, ip_text(copy[i].ip, text),
                copy[i].turn, copy[i].gold, (global_ticks - copy[i].last_seen) * 10);
}

// --- Okno ---
static void draw_lobby(Window* window, int cx, int cy, int cw, int ch) {
    (void)window; (void)cw; (void)ch;
    Player copy[LOBBY_PLAYERS];
    int count = snapshot(copy);
    char line[96], text[16];
    ksnprintf(line, sizeof(line), "Ty: %s (%s)", my_name, net_ip != 0 ? ip_text(net_ip, text) : "bez adresu");
    draw_text(cx + 12, cy + 8, line, 255, 215, 0);
    if (count == 0) draw_text(cx + 12, cy + 36, "Nikogo nie słychać. Uruchom drugą grę w tej samej sieci.", 160, 160, 180);
    for (int i = 0; i < count; i++) {
        ksnprintf(line, sizeof(line), "%d. %s  tura %u  złoto %d", i + 1, copy[i].name, copy[i].turn, copy[i].gold);
        draw_text(cx + 12, cy + 36 + i * 28, line, 255, 255, 255);
    }
}

static void give_1(Window* w, Widget* b) { (void)w; (void)b; lobby_give(1, 50); }
static void give_2(Window* w, Widget* b) { (void)w; (void)b; lobby_give(2, 50); }
static void give_3(Window* w, Widget* b) { (void)w; (void)b; lobby_give(3, 50); }
static void give_4(Window* w, Widget* b) { (void)w; (void)b; lobby_give(4, 50); }

void lobby_toggle_window(void) {
    if (lobby_window != 0) wm_toggle(lobby_window);
}

void lobby_init(void) {
    // Imię domyślne: "Wódz-" i końcówka adresu karty, żeby dwie gry nie nazywały się tak samo
    ksnprintf(my_name, sizeof(my_name), "Wódz-%02x%02x", my_mac[4], my_mac[5]);
    lobby_window = wm_create("Lobby", 300, 140, 470, 180, draw_lobby);
    static void (*const give[LOBBY_PLAYERS])(Window*, Widget*) = { give_1, give_2, give_3, give_4 };
    for (int i = 0; i < LOBBY_PLAYERS; i++) wm_add_button(lobby_window, 370, 30 + i * 28, 84, "Daj 50", give[i]);
    wm_hide(lobby_window);
    udp_bind(LOBBY_PORT, lobby_input, "lobby");
    net_timer_register(lobby_tick);
}
