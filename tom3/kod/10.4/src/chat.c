// --- PLIK: src/chat.c ---
// Sala Narad. Każda gra jest serwerem czatu (port 5000) i może być gościem na cudzej naradzie.
// Protokół to zwykłe linie tekstu w UTF-8, więc do rozmowy można dołączyć z dowolnego komputera
// programem netcat. Trzy rodzaje linii:
//     /imie Mieszko     - przedstawiam się
//     !zloto 50         - przekazuję gospodarzowi narady 50 sztuk złota
//     cokolwiek innego  - wypowiedź; gospodarz rozsyła ją pozostałym jako "[Mieszko] cokolwiek innego"

#include "chat.h"
#include "tcp.h"
#include "lobby.h"
#include "text.h"
#include "wm.h"
#include "game.h"
#include "sync.h"
#include "task.h"
#include "timer.h"
#include "audio.h"
#include "monitor.h"
#include "kprintf.h"

#define SEATS 4                     // Miejsc przy stole (poza gospodarzem)
#define LINE_MAX 120                // Najdłuższa wypowiedź w bajtach
#define HISTORY 8                   // Tyle ostatnich linii pokazuje okno

typedef struct {
    int used;
    TcpConnection* connection;
    char name[LOBBY_NAME];
} Seat;

static Seat seats[SEATS];
static TcpConnection* host = 0;     // Połączenie z cudzą naradą, gdy jesteśmy gośćmi
// Stół chroni MUTEKS, nie spinlock: rozsyłając wypowiedź, wołamy tcp_send, które może czekać
// na miejsce w buforze - a ze spinlockiem w ręku czekać nie wolno.
static Mutex table;

static char history[HISTORY][LINE_MAX + LOBBY_NAME + 4];
static int history_count = 0;
static Spinlock history_lock = SPINLOCK_INIT;
static unsigned int lines_relayed = 0, lines_rejected = 0, gold_received = 0, refused_full = 0;
static Window* chat_window = 0;

// Linia z sieci to cudzy tekst: sprawdzamy, że jest poprawnym UTF-8 bez znaków sterujących
static int line_is_clean(const char* line) {
    const unsigned char* p = (const unsigned char*)line;
    while (*p != 0) {
        unsigned int code = utf8_decode(&p);
        if (code < 32 || code == 127 || code == 0xFFFD) return 0;
    }
    return 1;
}

static void remember(const char* line) {
    spin_lock(&history_lock);
    if (history_count == HISTORY) {
        for (int i = 1; i < HISTORY; i++) for (unsigned int k = 0; k < sizeof(history[0]); k++) history[i - 1][k] = history[i][k];
        history_count--;
    }
    unsigned int k = 0;
    for (; k < sizeof(history[0]) - 1 && line[k] != 0; k++) history[history_count][k] = line[k];
    history[history_count][k] = 0;
    history_count++;
    spin_unlock(&history_lock);
    kprintf("[%u] Narada: %s\n", global_ticks, line);
    sound_effect(SOUND_COIN, 900, 3);
}

static void send_line(TcpConnection* connection, const char* line) {
    int length = 0;
    while (line[length] != 0) length++;
    tcp_send(connection, line, length);
    tcp_send(connection, "\n", 1);
}

// Rozsyła linię wszystkim przy stole oprócz jednego (tego, kto ją powiedział). Wołać z muteksem.
static void broadcast(const char* line, const Seat* except) {
    for (int i = 0; i < SEATS; i++) if (seats[i].used && &seats[i] != except) send_line(seats[i].connection, line);
}

// Czyta z połączenia jedną linię. Zwraca długość; -1 = rozmówca odszedł. Za długie linie są ucinane.
static int read_line(TcpConnection* connection, char* line, int size) {
    int length = 0;
    for (;;) {
        unsigned char c;
        if (tcp_receive(connection, &c, 1, 0) <= 0) return -1;
        if (c == '\r') continue;
        if (c == '\n') { line[length] = 0; return length; }
        if (length < size - 1) line[length++] = (char)c;
    }
}

// --- Gospodarz: jeden wątek na każdego gościa ---
static void guest_thread(void* arg) {
    Seat* seat = (Seat*)arg;
    char line[LINE_MAX], out[LINE_MAX + LOBBY_NAME + 4];
    ksnprintf(out, sizeof(out), "* do sali wchodzi %s", seat->name);
    remember(out);
    mutex_lock(&table);
    broadcast(out, seat);
    mutex_unlock(&table);

    for (;;) {
        int length = read_line(seat->connection, line, sizeof(line));
        if (length < 0) break;
        if (length == 0) continue;
        if (!line_is_clean(line)) { lines_rejected++; continue; }
        if (line[0] == '/' && line[1] == 'i' && line[2] == 'm' && line[3] == 'i' && line[4] == 'e' && line[5] == ' ' && line[6] != 0) {
            mutex_lock(&table);
            int k = 0;
            for (; k < LOBBY_NAME - 1 && line[6 + k] != 0; k++) seat->name[k] = line[6 + k];
            while (k > 0 && ((unsigned char)line[6 + k] & 0xC0) == 0x80) k--;    // Nie ucinamy w połowie znaku
            seat->name[k] = 0;
            mutex_unlock(&table);
            continue;
        }
        if (line[0] == '!' && line[1] == 'z' && line[2] == 'l' && line[3] == 'o' && line[4] == 't' && line[5] == 'o' && line[6] == ' ') {
            int amount = 0;
            for (const char* p = line + 7; *p >= '0' && *p <= '9' && amount < 100000; p++) amount = amount * 10 + (*p - '0');
            if (amount < 1 || amount > 1000) { lines_rejected++; continue; }     // Dar bez kwoty albo zbyt hojny, by był prawdziwy
            gold_add(amount);
            gold_received += (unsigned int)amount;
            ksnprintf(out, sizeof(out), "* %s przekazuje gospodarzowi %d sztuk złota", seat->name, amount);
        } else {
            ksnprintf(out, sizeof(out), "[%s] %s", seat->name, line);
        }
        remember(out);
        lines_relayed++;
        mutex_lock(&table);
        broadcast(out, seat);
        mutex_unlock(&table);
    }
    // Gość odszedł: najpierw znika ze stołu (pod muteksem - nikt już do niego nie napisze), potem zamykamy połączenie
    mutex_lock(&table);
    TcpConnection* mine = seat->connection;     // Po zwolnieniu miejsca seat->connection może już należeć do następcy
    seat->used = 0;
    ksnprintf(out, sizeof(out), "* %s opuszcza salę", seat->name);
    broadcast(out, 0);
    mutex_unlock(&table);
    remember(out);
    tcp_close(mine);
}

static void server_thread(void* arg) {
    (void)arg;
    TcpConnection* listener = tcp_listen(CHAT_PORT);
    if (listener == 0) return;
    int number = 0;
    for (;;) {
        TcpConnection* connection = tcp_accept(listener);
        Seat* seat = 0;
        mutex_lock(&table);
        for (int i = 0; i < SEATS && seat == 0; i++) if (!seats[i].used) seat = &seats[i];
        if (seat != 0) {
            seat->used = 1;
            seat->connection = connection;
            ksnprintf(seat->name, sizeof(seat->name), "gość %d", ++number);
            // Powitanie wysyłamy TU, z muteksem w ręku: od chwili zajęcia miejsca inni goście mogą do niego pisać,
            // a pierwszą linią, jaką zobaczy nowy gość, ma być powitanie - nie cudza wypowiedź.
            send_line(connection, "Sala Narad ASCII Empire. Przedstaw sie: /imie Twoje_imie");
        }
        mutex_unlock(&table);
        if (seat == 0 || task_create("narada", guest_thread, seat) == 0) {
            if (seat != 0) { mutex_lock(&table); seat->used = 0; mutex_unlock(&table); }
            refused_full++;
            send_line(connection, "Sala jest pelna. Sprobuj pozniej.");
            tcp_close(connection);
        }
    }
}

// --- Gość na cudzej naradzie ---
static unsigned int join_ip;
static unsigned short join_port;

static void join_thread(void* arg) {
    (void)arg;
    char text[16], line[LINE_MAX + LOBBY_NAME + 4];
    // 15 sekund cierpliwości: gdy zginie odpowiedź na nasze powitanie (SYN-ACK), niektórzy rozmówcy
    // ponawiają ją dopiero po kilku sekundach - a nie w odpowiedzi na nasz powtórzony SYN.
    TcpConnection* connection = tcp_connect(join_ip, join_port, 1500);
    if (connection == 0) {
        ksnprintf(line, sizeof(line), "* nie udało się wejść na naradę pod %s:%u", ip_text(join_ip, text), join_port);
        remember(line);
        return;
    }
    mutex_lock(&table);
    host = connection;
    mutex_unlock(&table);
    ksnprintf(line, sizeof(line), "/imie %s", lobby_my_name());
    send_line(connection, line);
    ksnprintf(line, sizeof(line), "* jesteśmy na naradzie pod %s:%u", ip_text(join_ip, text), join_port);
    remember(line);
    for (;;) {
        int length = read_line(connection, line, (int)sizeof(line));   // Gospodarz dokleja "[imię] " - linia bywa dłuższa niż LINE_MAX
        if (length < 0) break;
        if (length == 0 || !line_is_clean(line)) continue;
        remember(line);
    }
    mutex_lock(&table);
    host = 0;
    mutex_unlock(&table);
    tcp_close(connection);
    remember("* narada zakończona");
}

void chat_join(unsigned int ip, unsigned short port) {
    if (host != 0) { remember("* już jesteśmy na cudzej naradzie (rozkaz odejdz)"); return; }
    join_ip = ip; join_port = port;
    task_create("gość narady", join_thread, 0);
}

void chat_leave(void) {
    mutex_lock(&table);
    if (host != 0) tcp_close_sending(host);         // "Skończyłem nadawać": wątek gościa zobaczy koniec strumienia i posprząta
    mutex_unlock(&table);
}

// Nasza wypowiedź. U siebie rozsyłamy ją gościom z naszym imieniem; na cudzej naradzie wysyłamy gospodarzowi.
void chat_say(const char* text) {
    char out[LINE_MAX + LOBBY_NAME + 4];
    if (text[0] == 0 || !line_is_clean(text)) return;
    mutex_lock(&table);
    if (host != 0) {
        // Dar dla gospodarza: złoto musi najpierw opuścić nasz skarbiec. Warunek ten sam co u gospodarza: pełne "!zloto ".
        if (text[0] == '!' && text[1] == 'z' && text[2] == 'l' && text[3] == 'o' && text[4] == 't' && text[5] == 'o' && text[6] == ' ') {
            int amount = 0;
            for (const char* p = text + 7; *p >= '0' && *p <= '9' && amount < 100000; p++) amount = amount * 10 + (*p - '0');
            if (amount < 1 || amount > 1000 || gold < amount) { mutex_unlock(&table); remember("* nie masz tyle złota"); return; }
            gold_add(-amount);
        }
        send_line(host, text);
    } else {
        ksnprintf(out, sizeof(out), "[%s] %s", lobby_my_name(), text);
        broadcast(out, 0);
    }
    mutex_unlock(&table);
    ksnprintf(out, sizeof(out), "[%s] %s", lobby_my_name(), text);
    remember(out);
}

void chat_report(void) {
    char text[16];
    int present = 0;
    for (int i = 0; i < SEATS; i++) present += seats[i].used;
    kprintf("[%u] Narada: gości przy stole %d z %d; wypowiedzi rozesłanych %u, odrzuconych %u; złota w darze %u; odprawionych z braku miejsca %u; %s\n",
            global_ticks, present, SEATS, lines_relayed, lines_rejected, gold_received, refused_full, host != 0 ? "jesteśmy też gośćmi na cudzej naradzie" : "nie gościmy u nikogo");
    for (int i = 0; i < SEATS; i++)
        if (seats[i].used) kprintf("      %s (%s:%u)\n", seats[i].name, ip_text(tcp_remote_ip(seats[i].connection), text), tcp_remote_port(seats[i].connection));
}

static void draw_chat(Window* window, int cx, int cy, int cw, int ch) {
    (void)window; (void)cw; (void)ch;
    char copy[HISTORY][LINE_MAX + LOBBY_NAME + 4];
    spin_lock(&history_lock);
    int count = history_count;
    for (int i = 0; i < count; i++) for (unsigned int k = 0; k < sizeof(copy[0]); k++) copy[i][k] = history[i][k];
    spin_unlock(&history_lock);
    if (count == 0) draw_text(cx + 12, cy + 10, "Cisza. Rozkaz: czat <tekst>   albo   dolacz <adres>", 160, 160, 180);
    for (int i = 0; i < count; i++) {
        int system_line = (copy[i][0] == '*');
        draw_text(cx + 12, cy + 8 + i * 18, copy[i], system_line ? 160 : 255, system_line ? 160 : 255, system_line ? 180 : 255);
    }
}

void chat_toggle_window(void) { if (chat_window != 0) wm_toggle(chat_window); }

void chat_init(void) {
    mutex_init(&table, "stół narady");
    chat_window = wm_create("Narada", 120, 420, 640, 180, draw_chat);
    wm_hide(chat_window);
    task_create("sala narad", server_thread, 0);
}
