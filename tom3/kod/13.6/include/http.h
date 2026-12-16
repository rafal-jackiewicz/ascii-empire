// --- PLIK: include/http.h ---
// HTTP/1.1: protokół stron WWW. Tekstowe pytanie, tekstowe nagłówki odpowiedzi i dowolna zawartość.
#ifndef HTTP_H_INCLUDED
#define HTTP_H_INCLUDED

// Odbiorca zawartości: dostaje ją kawałkami, w miarę napływania. Zwraca 0, żeby przerwać pobieranie.
typedef int (*HttpSink)(const unsigned char* data, int length, void* context);

typedef struct {
    int status;                     // Kod odpowiedzi: 200, 404...; 0 = nie doszło do rozmowy
    unsigned int body_bytes;        // Ile bajtów zawartości odebrano
    int chunked;                    // Czy serwer przysłał zawartość w kawałkach ("chunked")
    char location[96];              // Dokąd odsyła przekierowanie (kody 301, 302...)
    const char* error;              // Słowny opis niepowodzenia albo 0
} HttpResult;

// Pobiera zasób spod adresu "http://serwer[:port]/ścieżka". Wołać tylko ze zwykłego wątku.
// Zwraca 1, gdy serwer odpowiedział kodem 200 i cała zawartość dotarła.
int http_get(const char* url, HttpSink sink, void* context, HttpResult* result);

void http_download_order(const char* arguments);    // Rozkaz "pobierz adres [PLIK]"

#endif
