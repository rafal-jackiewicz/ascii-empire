// --- PLIK: src/orders.c ---
// Rozkazy pisane w Kancelarii. Klawisze nam się skończyły, a sieć potrzebuje poleceń z parametrami
// ("ping 10.0.2.2"), więc pole tekstowe z rozdziału 5.2 zostaje wierszem poleceń.

#include "orders.h"
#include "net.h"
#include "ip.h"
#include "udp.h"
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
    if (word_is(text, "ping", &rest)) {
        unsigned int address;
        if (!ip_parse(rest, &address)) { ksnprintf(reply, reply_size, "ping: podaj adres, np. ping 10.0.2.2"); return 1; }
        if (!siec_gotowa) { ksnprintf(reply, reply_size, "brak karty sieciowej"); return 1; }
        icmp_ping(address);
        ksnprintf(reply, reply_size, "pytam %s - odpowiedzi w dzienniku", rest);
        return 1;
    }
    if (word_is(text, "adres", &rest)) {
        // adres 192.168.1.10 255.255.255.0 192.168.1.1 - ręczna zmiana ustawień
        unsigned int ip, mask, gateway;
        const char* p = rest;
        int ok = ip_parse(p, &ip);
        while (*p != 0 && *p != ' ') p++;
        while (*p == ' ') p++;
        ok = ok && ip_parse(p, &mask);
        while (*p != 0 && *p != ' ') p++;
        while (*p == ' ') p++;
        ok = ok && ip_parse(p, &gateway);
        if (!ok) { ksnprintf(reply, reply_size, "adres: podaj adres, maskę i bramę"); return 1; }
        dhcp_stop();
        net_ip = ip; net_mask = mask; net_gateway = gateway;
        kprintf("Poczta: nowe ustawienia wpisane ręcznie\n");
        ip_report();
        ksnprintf(reply, reply_size, "ustawienia zmienione");
        return 1;
    }
    if (word_is(text, "dhcp", &rest)) {
        if (!siec_gotowa) { ksnprintf(reply, reply_size, "brak karty sieciowej"); return 1; }
        dhcp_restart();
        ksnprintf(reply, reply_size, "szukam serwera DHCP");
        return 1;
    }
    if (word_is(text, "pomoc", &rest)) {
        ksnprintf(reply, reply_size, "rozkazy: siec, ramka, ping, adres, dhcp, pomoc");
        return 1;
    }
    return 0;
}
