// --- PLIK: src/orders.c ---
// Rozkazy pisane w Kancelarii. Klawisze nam się skończyły, a sieć potrzebuje poleceń z parametrami
// ("ping 10.0.2.2"), więc pole tekstowe z rozdziału 5.2 zostaje wierszem poleceń.

#include "orders.h"
#include "net.h"
#include "kprintf.h"

// Czy tekst zaczyna się od danego słowa (po którym jest koniec albo spacja)?
// Jeśli tak, *rest wskazuje to, co po słowie i spacjach - czyli parametry.
static int word_is(const char* text, const char* word, const char** rest) {
    int i = 0;
    while (word[i] != 0) { if (text[i] != word[i]) return 0; i++; }
    if (text[i] != 0 && text[i] != ' ') return 0;
    while (text[i] == ' ') i++;
    if (rest != 0) *rest = text + i;
    return 1;
}

int orders_execute(const char* text, char* reply, int reply_size) {
    const char* rest;
    while (*text == ' ') text++;
    if (word_is(text, "siec", &rest)) {
        net_report();
        ksnprintf(reply, reply_size, "raport o sieci jest w dzienniku");
        return 1;
    }
    if (word_is(text, "ramka", &rest)) {
        net_test_frame();
        ksnprintf(reply, reply_size, siec_gotowa ? "ramka próbna wysłana" : "brak karty sieciowej");
        return 1;
    }
    if (word_is(text, "pomoc", &rest)) {
        ksnprintf(reply, reply_size, "rozkazy: siec, ramka, pomoc");
        return 1;
    }
    return 0;
}
