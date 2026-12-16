// --- PLIK: src/orders.c ---
// Rozkazy pisane w Kancelarii. Klawisze nam się skończyły, a sieć potrzebuje poleceń z parametrami
// ("ping 10.0.2.2"), więc pole tekstowe z rozdziału 5.2 zostaje wierszem poleceń.

#include "hda.h"
#include "nvme.h"
#include "usbdisk.h"
#include "process.h"
#include "orders.h"
#include "net.h"
#include "ip.h"
#include "udp.h"
#include "lobby.h"
#include "tcp.h"
#include "chat.h"
#include "dns.h"
#include "http.h"
#include "scores.h"
#include "cpuid.h"
#include "vmm.h"
#include "pmm.h"
#include "map.h"
#include "timer.h"
#include "kprintf.h"
#include "pci.h"
#include "console.h"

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
        // Na prawdziwym komputerze dziennika nie widać od razu - najważniejsze mówimy więc na ekranie.
        // Odpowiedź ma najwyżej 63 bajty, stąd skrót.
        char a[16], b[16];
        if (!siec_gotowa) ksnprintf(reply, reply_size, "brak karty sieciowej; raport w dzienniku");
        else if (net_ip == 0) ksnprintf(reply, reply_size, "karta działa, adresu jeszcze nie ma; raport w dzienniku");
        else ksnprintf(reply, reply_size, "adres %s, brama %s; raport: dziennik", ip_text(net_ip, a), ip_text(net_gateway, b));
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
    if (word_is(text, "lobby", &rest)) {
        lobby_report();
        lobby_toggle_window();
        ksnprintf(reply, reply_size, "graczy w sieci: %d", lobby_count());
        return 1;
    }
    if (word_is(text, "imie", &rest)) {
        if (*rest == 0) { ksnprintf(reply, reply_size, "imie: podaj imię, np. imie Mieszko"); return 1; }
        lobby_set_name(rest);
        ksnprintf(reply, reply_size, "imię ustawione");
        return 1;
    }
    if (word_is(text, "daj", &rest)) {
        // daj 1 50 - pięćdziesiąt sztuk złota dla gracza numer 1 ze spisu
        int player = 0, amount = 0;
        while (*rest >= '0' && *rest <= '9') player = player * 10 + (*rest++ - '0');
        while (*rest == ' ') rest++;
        while (*rest >= '0' && *rest <= '9' && amount < 100000) amount = amount * 10 + (*rest++ - '0');
        if (player == 0 || amount == 0) { ksnprintf(reply, reply_size, "daj: podaj numer gracza i kwotę, np. daj 1 50"); return 1; }
        ksnprintf(reply, reply_size, lobby_give(player, amount) ? "złoto wysłane" : "nie wysłano");
        return 1;
    }
    if (word_is(text, "polacz", &rest)) {
        // polacz 10.0.2.2 7777 - próbne połączenie TCP
        unsigned int address, port = 0;
        if (!ip_parse(rest, &address)) { ksnprintf(reply, reply_size, "polacz: podaj adres i port"); return 1; }
        while (*rest != 0 && *rest != ' ') rest++;
        while (*rest == ' ') rest++;
        while (*rest >= '0' && *rest <= '9' && port < 100000) port = port * 10 + (unsigned int)(*rest++ - '0');
        if (port == 0 || port > 65535) { ksnprintf(reply, reply_size, "polacz: podaj port od 1 do 65535"); return 1; }
        tcp_demo_connect(address, (unsigned short)port);
        ksnprintf(reply, reply_size, "łączę - przebieg w dzienniku");
        return 1;
    }
    if (word_is(text, "tcp", &rest)) {
        tcp_report();
        ksnprintf(reply, reply_size, "raport o połączeniach jest w dzienniku");
        return 1;
    }
    if (word_is(text, "psuj", &rest)) {
        // psuj 5 - gub co piątą ramkę z segmentem TCP, w każdą stronę; psuj 0 - przestań
        int every = 0;
        while (*rest >= '0' && *rest <= '9' && every < 10000) every = every * 10 + (*rest++ - '0');
        if (every == 1) { ksnprintf(reply, reply_size, "psuj 1 zgubiłoby wszystko - podaj 2 lub więcej"); return 1; }
        net_set_loss(every);
        ksnprintf(reply, reply_size, every ? "sieć gubi ramki" : "sieć naprawiona");
        return 1;
    }
    if (word_is(text, "uruchom", &rest)) {
        // uruchom herold - start programu użytkownika o podanej nazwie
        if (*rest == 0) { ksnprintf(reply, reply_size, "uruchom: podaj nazwę programu"); return 1; }
        unsigned int pid = process_spawn(rest, PARENT_NONE);
        if (pid != 0) ksnprintf(reply, reply_size, "program %s ruszył (numer %u)", rest, pid);
        else ksnprintf(reply, reply_size, "nie ma programu %s", rest);
        return 1;
    }
    if (word_is(text, "czat", &rest)) {
        if (*rest == 0) { ksnprintf(reply, reply_size, "czat: napisz, co chcesz powiedzieć"); return 1; }
        chat_say(rest);
        reply[0] = 0;
        return 1;
    }
    if (word_is(text, "narada", &rest)) {
        chat_report();
        chat_toggle_window();
        ksnprintf(reply, reply_size, "sala narad: port %d", CHAT_PORT);
        return 1;
    }
    if (word_is(text, "dolacz", &rest)) {
        // dolacz 10.0.2.2 [port] - idziemy na cudzą naradę
        unsigned int address, port = 0;
        if (!ip_parse(rest, &address)) { ksnprintf(reply, reply_size, "dolacz: podaj adres gospodarza"); return 1; }
        while (*rest != 0 && *rest != ' ') rest++;
        while (*rest == ' ') rest++;
        while (*rest >= '0' && *rest <= '9' && port < 100000) port = port * 10 + (unsigned int)(*rest++ - '0');
        if (port == 0) port = CHAT_PORT;
        if (port > 65535) { ksnprintf(reply, reply_size, "dolacz: zły port"); return 1; }
        chat_join(address, (unsigned short)port);
        ksnprintf(reply, reply_size, "idę na naradę");
        return 1;
    }
    if (word_is(text, "odejdz", &rest)) {
        chat_leave();
        ksnprintf(reply, reply_size, "opuszczam naradę");
        return 1;
    }
    if (word_is(text, "dns", &rest)) {
        if (*rest == 0) { ksnprintf(reply, reply_size, "dns: podaj nazwę, np. dns debian.org"); return 1; }
        dns_lookup_order(rest);
        ksnprintf(reply, reply_size, "pytam o %s - odpowiedź w dzienniku", rest);
        return 1;
    }
    if (word_is(text, "serwernazw", &rest)) {
        // serwernazw 10.0.2.2 5353 - inny serwer nazw niż ten z DHCP (port domyślnie 53)
        unsigned int address, port = 0;
        if (!ip_parse(rest, &address)) { ksnprintf(reply, reply_size, "serwernazw: podaj adres i port"); return 1; }
        while (*rest != 0 && *rest != ' ') rest++;
        while (*rest == ' ') rest++;
        while (*rest >= '0' && *rest <= '9' && port < 100000) port = port * 10 + (unsigned int)(*rest++ - '0');
        if (port == 0) port = 53;
        if (port > 65535) { ksnprintf(reply, reply_size, "serwernazw: zły port"); return 1; }
        dns_set_server(address, (unsigned short)port);
        ksnprintf(reply, reply_size, "serwer nazw zmieniony");
        return 1;
    }
    if (word_is(text, "pobierz", &rest)) {
        // pobierz http://10.0.2.2:8000/wyniki.txt [PLIK.TXT]
        if (*rest == 0) { ksnprintf(reply, reply_size, "pobierz: podaj adres http://..."); return 1; }
        http_download_order(rest);
        ksnprintf(reply, reply_size, "pobieram - wynik w dzienniku");
        return 1;
    }
    if (word_is(text, "wyniki", &rest))     { scores_fetch();  ksnprintf(reply, reply_size, "pobieram tablicę wyników"); return 1; }
    if (word_is(text, "zglos", &rest))      { scores_submit(); ksnprintf(reply, reply_size, "zgłaszam wynik"); return 1; }
    if (word_is(text, "serwer", &rest))     {
        if (*rest != 0) { scores_set_server(rest); ksnprintf(reply, reply_size, "serwer gry ustawiony"); }
        else ksnprintf(reply, reply_size, "serwer gry: %s", scores_server());
        return 1;
    }
    if (word_is(text, "scenariusz", &rest)) { ksnprintf(reply, reply_size, scores_scenario(rest) ? "pobieram scenariusz" : "zła nazwa scenariusza"); return 1; }
    if (word_is(text, "procesor", &rest)) {
        cpuid_report();
        ksnprintf(reply, reply_size, "raport o procesorze jest w dzienniku");
        return 1;
    }
    if (word_is(text, "wyprawa", &rest)) {
        // wyprawa 40000 60000 - kamera skacze do pola o podanych współrzędnych
        int tx = 0, ty = 0;
        while (*rest >= '0' && *rest <= '9') tx = tx * 10 + (*rest++ - '0');
        while (*rest == ' ') rest++;
        while (*rest >= '0' && *rest <= '9') ty = ty * 10 + (*rest++ - '0');
        if (tx >= WORLD_TILES || ty >= WORLD_TILES) { ksnprintf(reply, reply_size, "świat kończy się na polu %d", WORLD_TILES - 1); return 1; }
        camera_jump(tx, ty);
        kprintf("[%u] Wyprawa: kamera nad polem (%d, %d); to pole leży pod adresem %p\n", global_ticks, tx, ty, (void*)tile_at(tx, ty));
        ksnprintf(reply, reply_size, "wyprawa do pola %d, %d", tx, ty);
        return 1;
    }
    if (word_is(text, "hda", &rest)) {                      // Rozdział 13.5: kodeki HD Audio i droga dźwięku
        hda_report();
        logwin_show();
        ksnprintf(reply, reply_size, "HD Audio: kodeków %u", hda_info.codec_count);
        return 1;
    }
    if (word_is(text, "glosnosc", &rest)) {                 // Rozdział 13.6: glosnosc N, N od 0 (cisza) do 10
        if (!hda_ready) { ksnprintf(reply, reply_size, "głośność ustawia się tylko dla karty HD Audio"); return 1; }
        if (*rest < '0' || *rest > '9') { ksnprintf(reply, reply_size, "podaj poziom: glosnosc 0 ... glosnosc %d", HDA_VOLUME_MAX); return 1; }
        int level = 0;
        while (*rest >= '0' && *rest <= '9' && level < 100) level = level * 10 + (*rest++ - '0');
        ksnprintf(reply, reply_size, "głośność %d z %d", hda_set_volume(level), HDA_VOLUME_MAX);
        return 1;
    }
    if (word_is(text, "nvme", &rest)) {                     // Rozdział 13.3: wizytówka dysku NVMe
        const char* after;
        if (word_is(rest, "sektor", &after)) {              // nvme sektor N - pierwsze bajty sektora N
            unsigned long number = 0;
            while (*after >= '0' && *after <= '9') number = number * 10 + (unsigned long)(*after++ - '0');
            nvme_dump_sector(number);
        } else nvme_report();
        logwin_show();
        ksnprintf(reply, reply_size, "dysk NVMe: %s", nvme_info.present ? nvme_info.model : "brak");
        return 1;
    }
    if (word_is(text, "sprzet", &rest)) {
        pci_report(1);
        logwin_show();
        ksnprintf(reply, reply_size, "spis urządzeń PCI: %d pozycji (w dzienniku)", pci_device_count());
        return 1;
    }
    if (word_is(text, "dziennik", &rest)) {
        // dziennik          - okno z końcem dziennika jądra
        // dziennik starsze  - strona wcześniej;  dziennik nowsze - strona później
        // dziennik poczatek - pierwsza strona (to, co jądro wypisało zaraz po starcie)
        // (przyciski w oknie robią to samo, ale na obcym komputerze mysz może nie działać)
        const char* after;
        if (word_is(rest, "starsze", &after)) logwin_page(-1);
        else if (word_is(rest, "nowsze", &after)) logwin_page(1);
        else if (word_is(rest, "poczatek", &after)) logwin_page(0);
        else if (word_is(rest, "zapisz", &after)) {         // Rozdział 13.2: dopisz dziennik na pamięć USB teraz
            usbdisk_flush();
            ksnprintf(reply, reply_size, "dziennik: zapis na pamięć USB zamówiony");
            return 1;
        }
        else logwin_show();
        ksnprintf(reply, reply_size, "dziennik jądra: %u linii w pamięci", console_line_count());
        return 1;
    }
    if (word_is(text, "pamiec", &rest)) {
        kprintf("[%u] Pamięć: %u ramek RAM (%u MB), wolnych %u; powyżej 4 GB leży %u ramek (%u MB); odkrytych regionów świata %u z %u\n",
                global_ticks, pmm_total_count(), pmm_total_count() / 256, pmm_free_count(),
                pmm_high_count(), pmm_high_count() / 256, world_discovered_count(), WORLD_REGION_COUNT);
        ksnprintf(reply, reply_size, "raport o pamięci jest w dzienniku");
        return 1;
    }
    if (word_is(text, "strona", &rest)) {
        // Adres szesnastkowo, z "0x" albo bez
        uptr address = 0;
        if (rest[0] == '0' && (rest[1] == 'x' || rest[1] == 'X')) rest += 2;
        for (; *rest != 0; rest++) {
            char c = *rest;
            unsigned int digit = (c >= '0' && c <= '9') ? (unsigned int)(c - '0') : (c >= 'a' && c <= 'f') ? (unsigned int)(c - 'a' + 10)
                               : (c >= 'A' && c <= 'F') ? (unsigned int)(c - 'A' + 10) : 16;
            if (digit == 16) { ksnprintf(reply, reply_size, "strona ADRES - adres szesnastkowo"); return 1; }
            address = (address << 4) | digit;
        }
        vmm_explain(address);
        ksnprintf(reply, reply_size, "rozbiór adresu jest w dzienniku");
        return 1;
    }
    if (word_is(text, "dziura", &rest)) {
        // Adres z "dziury" między połowami przestrzeni adresowej. Nie ma dla niego tablic stron,
        // bo procesor nawet do nich nie zajrzy: zgłosi wyjątek nr 13, a nie błąd strony.
        kprintf("[%u] Test: czytam spod adresu niekanonicznego 0x0000800000000000...\n", global_ticks);
        volatile unsigned int* nowhere = (volatile unsigned int*)0x0000800000000000ul;
        ksnprintf(reply, reply_size, "przeczytano %u", *nowhere);
        return 1;
    }
    if (word_is(text, "wykonaj", &rest)) {
        // Jeden bajt 0xC3 to kompletna funkcja: rozkaz ret. Leży w zmiennej, czyli w DANYCH.
        // Bez bitu NX procesor wykonałby ją bez mrugnięcia - tak działały ataki "wstrzykiwania kodu".
        static unsigned char injected[1] = { 0xC3 };
        kprintf("[%u] Test: skaczę do kodu wpisanego w zmienną pod adresem %p...\n", global_ticks, (void*)injected);
        ((void (*)(void))(uptr)injected)();
        ksnprintf(reply, reply_size, "kod z danych WYKONANY - zakaz NX nie działa");
        kprintf("[%u] Test: kod z danych został wykonany (procesor bez NX?)\n", global_ticks);
        return 1;
    }
    if (word_is(text, "przepisz", &rest)) {
        // Jądro próbuje nadpisać pierwszy bajt własnej funkcji. Od rozdziału 10.3 kod jądra jest
        // tylko do odczytu, a bit WP sprawia, że zakaz obowiązuje także pierścień 0.
        volatile unsigned char* code = (volatile unsigned char*)(uptr)cpuid_report;
        kprintf("[%u] Test: nadpisuję pierwszy bajt funkcji cpuid_report pod adresem %p...\n", global_ticks, (void*)code);
        *code = 0xC3;
        ksnprintf(reply, reply_size, "kod jądra NADPISANY - ochrona nie działa");
        return 1;
    }
    if (word_is(text, "stos", &rest)) {
        // Niszczymy wskaźnik stosu i wykonujemy nieistniejący rozkaz. Procesor chce odłożyć stan
        // na stos, którego nie ma -> błąd strony; chce odłożyć stan błędu strony -> znów błąd.
        // To jest PODWÓJNY BŁĄD (wyjątek nr 8). Raport zobaczymy tylko dzięki stosowi awaryjnemu.
        kprintf("[%u] Test: psuję wskaźnik stosu i wykonuję nieistniejący rozkaz...\n", global_ticks);
        __asm__ volatile("mov $0x1000, %rsp\n ud2");
        return 1;
    }
    if (word_is(text, "pomoc", &rest)) {
        ksnprintf(reply, reply_size, "siec ping lobby daj czat narada dns pobierz wyniki zglos");
        return 1;
    }
    return 0;
}
