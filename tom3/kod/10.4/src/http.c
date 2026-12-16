// --- PLIK: src/http.c ---
// Klient HTTP/1.1. Składamy tu wszystko, co powstało w tej części: nazwę zamienia na adres DNS,
// połączenie daje TCP, a my dokładamy ostatnią, tekstową warstwę.
//
//   My:      GET /wyniki.txt HTTP/1.1          <- czego chcemy
//            Host: serwer.example              <- od kogo (jeden komputer obsługuje wiele nazw)
//            Connection: close                 <- po odpowiedzi rozłącz się
//            (pusta linia)
//   Serwer:  HTTP/1.1 200 OK                   <- linia stanu
//            Content-Length: 123               <- nagłówki
//            (pusta linia)
//            ...123 bajty zawartości...

#include "http.h"
#include "tcp.h"
#include "dns.h"
#include "vfs.h"
#include "sysnum.h"
#include "task.h"
#include "timer.h"
#include "kprintf.h"

#define HEADER_MAX 2048             // Nagłówki dłuższe niż 2 KB uznajemy za próbę zalania nas danymi
#define BODY_MAX (1024 * 1024)      // Największa zawartość, jaką zgodzimy się pobrać
#define HTTP_WAIT 3000              // Na kolejne bajty czekamy najwyżej 30 sekund

// Czytanie z połączenia przez mały bufor: nagłówki czytamy po znaku, a nie chcemy wołać TCP dla każdego
typedef struct {
    TcpConnection* connection;
    unsigned char data[512];
    int at, count;
} Reader;

// Następny bajt; -1 = koniec strumienia albo zbyt długa cisza
static int next_byte(Reader* reader) {
    if (reader->at == reader->count) {
        int got = tcp_receive(reader->connection, reader->data, sizeof(reader->data), HTTP_WAIT);
        if (got <= 0) return -1;
        reader->at = 0;
        reader->count = got;
    }
    return reader->data[reader->at++];
}

// Linia zakończona CR LF (bez tych znaków). Zwraca długość, -1 (dane się skończyły) albo -2 (linia za długa).
static int read_line(Reader* reader, char* line, int size) {
    int length = 0;
    for (;;) {
        int c = next_byte(reader);
        if (c < 0) return -1;
        if (c == '\n') { line[length] = 0; return length; }
        if (c == '\r') continue;
        if (length >= size - 1) return -2;                  // Linia dłuższa niż bufor: nie udajemy, że ją rozumiemy
        line[length++] = (char)c;
    }
}

// Czy linia zaczyna się od nazwy nagłówka? Nazwy nagłówków nie rozróżniają wielkości liter.
// Zwraca wskaźnik na wartość (za dwukropkiem i spacjami) albo 0.
static const char* header_value(const char* line, const char* name) {
    int i = 0;
    for (; name[i] != 0; i++) {
        char a = line[i], b = name[i];
        if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
        if (a != b) return 0;
    }
    if (line[i] != ':') return 0;
    i++;
    while (line[i] == ' ' || line[i] == '\t') i++;
    return line + i;
}

// Przekazuje odbiorcy dokładnie 'bytes' bajtów zawartości. 1 = wszystko dotarło.
static int pass_body(Reader* reader, unsigned int bytes, HttpSink sink, void* context, HttpResult* result) {
    while (bytes > 0) {
        // W buforze czytnika mogą już leżeć bajty zawartości (przyszły razem z nagłówkami)
        if (reader->at == reader->count) {
            int got = tcp_receive(reader->connection, reader->data, sizeof(reader->data), HTTP_WAIT);
            if (got <= 0) return 0;
            reader->at = 0;
            reader->count = got;
        }
        unsigned int have = (unsigned int)(reader->count - reader->at);
        unsigned int part = have < bytes ? have : bytes;
        if (result->body_bytes + part > BODY_MAX) { result->error = "zawartość większa niż limit"; return 0; }
        if (sink != 0 && !sink(reader->data + reader->at, (int)part, context)) { result->error = "odbiorca przerwał pobieranie"; return 0; }
        reader->at += (int)part;
        result->body_bytes += part;
        bytes -= part;
    }
    return 1;
}

int http_get(const char* url, HttpSink sink, void* context, HttpResult* result) {
    char host[64], path[128], line[256];
    unsigned int port = 80, address;
    result->status = 0; result->body_bytes = 0; result->chunked = 0; result->location[0] = 0; result->error = 0;

    // 1. Rozbiór adresu: http://serwer[:port]/ścieżka
    const char* p = url;
    const char* prefix = "http://";
    for (int i = 0; prefix[i] != 0; i++) if (*p++ != prefix[i]) { result->error = "adres musi zaczynać się od http://"; return 0; }
    int n = 0;
    while (*p != 0 && *p != '/' && *p != ':' && n < (int)sizeof(host) - 1) host[n++] = *p++;
    host[n] = 0;
    if (*p == ':') {
        port = 0;
        for (p++; *p >= '0' && *p <= '9' && port < 100000; p++) port = port * 10 + (unsigned int)(*p - '0');
    }
    if (n == 0 || port == 0 || port > 65535 || (*p != 0 && *p != '/')) { result->error = "niepoprawny adres"; return 0; }
    n = 0;
    if (*p == 0) path[n++] = '/';
    while (*p != 0 && *p != ' ' && n < (int)sizeof(path) - 1) path[n++] = *p++;
    path[n] = 0;

    // 2. Nazwa -> adres, potem połączenie
    if (!dns_resolve(host, &address)) { result->error = "nie znam adresu serwera"; return 0; }
    // Na połączenie czekamy do 15 sekund: przy złej sieci pierwsze próby (po 0, 1 i 3 s) potrafią przepaść wszystkie
    TcpConnection* connection = tcp_connect(address, (unsigned short)port, 1500);
    if (connection == 0) { result->error = "serwer nie przyjmuje połączeń"; return 0; }

    // 3. Pytanie. Koniec każdej linii to DWA znaki, CR i LF - także pustej linii, która kończy nagłówki.
    int length = ksnprintf(line, sizeof(line), "GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: ASCII-Empire/3\r\nConnection: close\r\n\r\n", path, host);
    // ksnprintf zwraca długość, jakiej tekst POTRZEBOWAŁ. Gdyby nie zmieścił się w buforze, wysłalibyśmy pytanie
    // ucięte, a za nim bajty spoza tablicy - więc zanim cokolwiek wyślemy, sprawdzamy.
    if (length >= (int)sizeof(line)) { result->error = "adres jest za długi"; tcp_close(connection); return 0; }
    tcp_send(connection, line, length);

    // 4. Linia stanu: "HTTP/1.1 200 OK"
    Reader reader;
    reader.connection = connection; reader.at = 0; reader.count = 0;
    int ok = 0, header_bytes = 0;
    long long content_length = -1;
    if (read_line(&reader, line, sizeof(line)) < 12 || line[0] != 'H' || line[1] != 'T' || line[2] != 'T' || line[3] != 'P' || line[4] != '/' || line[8] != ' ') {
        result->error = "odpowiedź nie wygląda na HTTP";
        goto done;
    }
    for (int i = 9; i < 12; i++) {
        if (line[i] < '0' || line[i] > '9') { result->error = "odpowiedź nie wygląda na HTTP"; goto done; }
        result->status = result->status * 10 + (line[i] - '0');
    }

    // 5. Nagłówki: "Nazwa: wartość", aż do pustej linii. Interesują nas trzy.
    for (;;) {
        int size = read_line(&reader, line, sizeof(line));
        if (size == -2) { result->error = "linia nagłówka jest za długa"; goto done; }
        if (size < 0) { result->error = "połączenie urwało się w nagłówkach"; goto done; }
        if (size == 0) break;
        header_bytes += size;
        if (header_bytes > HEADER_MAX) { result->error = "nagłówki odpowiedzi są za długie"; goto done; }
        const char* value;
        if ((value = header_value(line, "content-length")) != 0) {
            content_length = 0;
            for (; *value >= '0' && *value <= '9' && content_length <= BODY_MAX; value++) content_length = content_length * 10 + (*value - '0');
        } else if ((value = header_value(line, "transfer-encoding")) != 0) {
            if (value[0] == 'c' || value[0] == 'C') result->chunked = 1;
        } else if ((value = header_value(line, "location")) != 0) {
            int i = 0;
            for (; i < (int)sizeof(result->location) - 1 && value[i] >= 32 && value[i] < 127; i++) result->location[i] = value[i];
            result->location[i] = 0;
        }
    }
    if (result->status != 200) { result->error = (result->status >= 300 && result->status < 400) ? "serwer odsyła pod inny adres" : "serwer odpowiedział kodem innym niż 200"; goto done; }

    // 6. Zawartość - na jeden z trzech sposobów
    if (result->chunked) {
        // KAWAŁKI: linia z długością kawałka zapisaną SZESNASTKOWO, kawałek, CR LF; kawałek o długości zero kończy.
        // Tak odpowiada serwer, który zaczyna wysyłać, zanim sam wie, ile tego będzie.
        for (;;) {
            if (read_line(&reader, line, sizeof(line)) < 1) { result->error = "błąd w podziale na kawałki"; goto done; }
            unsigned int size = 0;
            int digits = 0;
            for (const char* c = line; ; c++, digits++) {
                int v = (*c >= '0' && *c <= '9') ? *c - '0' : (*c >= 'a' && *c <= 'f') ? *c - 'a' + 10 : (*c >= 'A' && *c <= 'F') ? *c - 'A' + 10 : -1;
                if (v < 0) break;
                if (digits >= 6) { result->error = "kawałek jest za duży"; goto done; }
                size = size * 16 + (unsigned int)v;
            }
            if (digits == 0) { result->error = "błąd w podziale na kawałki"; goto done; }
            if (size == 0) { ok = 1; break; }
            if (!pass_body(&reader, size, sink, context, result)) { if (result->error == 0) result->error = "połączenie urwało się w środku kawałka"; goto done; }
            if (read_line(&reader, line, sizeof(line)) != 0) { result->error = "błąd w podziale na kawałki"; goto done; }
        }
    } else if (content_length >= 0) {
        // ZNANA DŁUGOŚĆ: czytamy dokładnie tyle bajtów. Mniej znaczy, że połączenie się urwało.
        if (content_length > BODY_MAX) { result->error = "zawartość większa niż limit"; goto done; }
        ok = pass_body(&reader, (unsigned int)content_length, sink, context, result);
        if (!ok && result->error == 0) result->error = "połączenie urwało się przed końcem zawartości";
    } else {
        // BEZ DŁUGOŚCI: zawartość kończy się tam, gdzie serwer zamknie połączenie
        ok = 1;
        for (;;) {
            if (reader.at == reader.count) {
                int got = tcp_receive(connection, reader.data, sizeof(reader.data), HTTP_WAIT);
                if (got == 0) break;
                if (got < 0) { ok = 0; result->error = "połączenie zerwane"; break; }
                reader.at = 0; reader.count = got;
            }
            if (!pass_body(&reader, (unsigned int)(reader.count - reader.at), sink, context, result)) { ok = 0; break; }
        }
    }
done:
    tcp_close(connection);
    return ok;
}

// ROZKAZ "pobierz adres [PLIK]": zawartość trafia do pliku na dysku gry albo - bez nazwy pliku -
// jej pierwsze linie do dziennika.
static char order_url[160], order_file[40];
static volatile int order_busy = 0;
static struct { int file; unsigned int sum; int shown; char first[80]; } target;

static int order_sink(const unsigned char* data, int length, void* context) {
    (void)context;
    for (int i = 0; i < length; i++) target.sum = target.sum * 31 + data[i];       // Prosta suma do porównania z oryginałem
    for (int i = 0; i < length && target.shown < (int)sizeof(target.first) - 1; i++) {
        if (data[i] == '\n' || data[i] == '\r') { target.shown = sizeof(target.first); break; }
        target.first[target.shown++] = (data[i] >= 32 && data[i] < 127) ? (char)data[i] : '?';
        target.first[target.shown] = 0;
    }
    if (target.file >= 0 && vfs_write(target.file, data, (unsigned int)length) != length) return 0;
    return 1;
}

static void order_thread(void* arg) {
    (void)arg;
    HttpResult result;
    char path[64];
    unsigned int start = global_ticks;
    target.file = -1; target.sum = 0; target.shown = 0; target.first[0] = 0;
    if (order_file[0] != 0) {
        ksnprintf(path, sizeof(path), "/dysk/%s", order_file);
        target.file = vfs_open(path, O_WRITE | O_CREATE | O_TRUNC);
        if (target.file < 0) { kprintf("[%u] HTTP: nie mogę utworzyć pliku %s (czy jest dysk?)\n", global_ticks, path); order_busy = 0; return; }
    }
    int ok = http_get(order_url, order_sink, 0, &result);
    if (target.file >= 0) vfs_close(target.file);
    if (ok) {
        kprintf("[%u] HTTP: %s - kod 200, %u bajtów%s, suma 0x%08x, czas %u ms%s%s\n", global_ticks, order_url, result.body_bytes,
                result.chunked ? " (w kawałkach)" : "", target.sum, (global_ticks - start) * 10, target.file >= 0 ? ", zapisano w /dysk/" : "", order_file);
        kprintf("      pierwsza linia: \"%s\"\n", target.first);
    } else {
        kprintf("[%u] HTTP: %s - niepowodzenie: %s (kod %d%s%s)\n", global_ticks, order_url, result.error ? result.error : "?", result.status,
                result.location[0] ? ", nowy adres: " : "", result.location);
        if (target.file >= 0) { vfs_unlink(path); kprintf("      niepełny plik %s usunięty\n", path); }
    }
    order_busy = 0;
}

void http_download_order(const char* arguments) {
    if (order_busy) { kprintf("[%u] HTTP: poprzednie pobieranie jeszcze trwa\n", global_ticks); return; }
    int i = 0;
    for (; i < (int)sizeof(order_url) - 1 && arguments[i] != 0 && arguments[i] != ' '; i++) order_url[i] = arguments[i];
    order_url[i] = 0;
    while (arguments[i] == ' ') i++;
    int k = 0;
    for (; k < (int)sizeof(order_file) - 1 && arguments[i] != 0 && arguments[i] != ' '; i++, k++) order_file[k] = arguments[i];
    order_file[k] = 0;
    order_busy = 1;
    task_create("pobieranie", order_thread, 0);
}
