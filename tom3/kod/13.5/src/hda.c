// --- PLIK: src/hda.c ---
// KARTA DŹWIĘKOWA HD AUDIO, część pierwsza (rozdział 13.5): uruchomić kontroler, znaleźć kodeki,
// zapytać każdy o budowę i wyznaczyć drogę, którą dźwięk dojdzie do głośnika. Jeszcze nic nie gra.
//
// Karta "HD Audio" to dwa osobne światy połączone kilkoma przewodami:
//   KONTROLER - urządzenie PCI w komputerze. Umie przesyłać rozkazy i strumienie próbek. O dźwięku
//               nie wie nic.
//   KODEK     - osobny układ scalony (w laptopie: Realtek). To on ma przetworniki, wzmacniacze
//               i gniazda. Jest zbudowany z klocków - "widżetów" - połączonych w graf, a graf
//               jest INNY w każdym modelu.
// Dlatego sterownik HD Audio nie może mieć budowy kodeka wpisanej na sztywno: musi ją przeczytać.
//
// Rozmowa z kodekiem to dwa pierścienie w naszej pamięci (znów!):
//   CORB - my wpisujemy rozkazy po 4 bajty, kontroler wysyła je do kodeków,
//   RIRB - kontroler wpisuje odpowiedzi po 8 bajtów.

#include "io.h"
#include "kprintf.h"
#include "pci.h"
#include "pmm.h"
#include "vmm.h"
#include "hpet.h"
#include "timer.h"
#include "hda.h"

// REJESTRY KONTROLERA (pamięć wskazana przez BAR0)
#define REG_GCAP      0x00      // 16 bitów: ile strumieni wyjściowych (bity 12-15) i wejściowych (8-11), bit 0: adresy 64-bitowe
#define REG_VMIN      0x02      // Wersja: część po kropce...
#define REG_VMAJ      0x03      // ...i przed kropką
#define REG_GCTL      0x08      // Bit 0 (CRST): 0 = kontroler w resecie, 1 = pracuje
#define REG_STATESTS  0x0E      // 16 bitów: bit n = pod adresem n zgłosił się kodek
#define REG_INTCTL    0x20      // Zgody na przerwania (na tym etapie: żadnych)
#define REG_CORBLBASE 0x40      // Adres pierścienia rozkazów
#define REG_CORBUBASE 0x44
#define REG_CORBWP    0x48      // 16 bitów: do którego miejsca MY dopisaliśmy
#define REG_CORBRP    0x4A      // 16 bitów: do którego miejsca kontroler wysłał; bit 15 = zeruj wskaźnik
#define REG_CORBCTL   0x4C      // 8 bitów: bit 1 = pierścień pracuje
#define REG_CORBSIZE  0x4E      // 8 bitów: bity 0-1 wybrany rozmiar, bity 4-7 rozmiary obsługiwane
#define REG_RIRBLBASE 0x50      // Adres pierścienia odpowiedzi
#define REG_RIRBUBASE 0x54
#define REG_RIRBWP    0x58      // 16 bitów: do którego miejsca kontroler dopisał; bit 15 = zeruj wskaźnik
#define REG_RINTCNT   0x5A      // 16 bitów: po ilu odpowiedziach zgłaszać przerwanie
#define REG_RIRBCTL   0x5C      // 8 bitów: bit 1 = pierścień pracuje, bit 0 = zaznaczaj w rejestrze stanu nadejście odpowiedzi
#define REG_RIRBSTS   0x5D      // 8 bitów: bit 0 = przyszła odpowiedź, bit 2 = przepełnienie (kasowane wpisaniem 1)
#define REG_RIRBSIZE  0x5E

static PciDevice* hda_pci = 0;
static volatile unsigned char* regs = 0;
static volatile unsigned int* corb = 0;         // Rozkazy po 4 bajty
static volatile unsigned int* rirb = 0;         // Odpowiedzi po 8 bajtów: [odpowiedź, od kogo]
static unsigned int corb_entries = 256, rirb_entries = 256;
static unsigned int corb_write = 0, rirb_read = 0;
static unsigned int commands_sent = 0, commands_failed = 0;

HdaInfo hda_info;

static unsigned char  r8(unsigned int o)  { return *(volatile unsigned char*)(regs + o); }
static unsigned short r16(unsigned int o) { return *(volatile unsigned short*)(regs + o); }
static unsigned int   r32(unsigned int o) { return *(volatile unsigned int*)(regs + o); }
static void w8(unsigned int o, unsigned char v)   { *(volatile unsigned char*)(regs + o) = v; }
static void w16(unsigned int o, unsigned short v) { *(volatile unsigned short*)(regs + o) = v; }
static void w32(unsigned int o, unsigned int v)   { *(volatile unsigned int*)(regs + o) = v; }

static unsigned long long now_ms() {
    return hpet_present ? hpet_now_ns() / 1000000 : (unsigned long long)global_ticks * 10;
}
static void wait_ms(unsigned int ms) {
    unsigned long long end = now_ms() + ms;
    while (now_ms() < end) __asm__ volatile("pause");
}

// Rozmiar pierścienia: rejestr mówi, które rozmiary kontroler obsługuje (bit 4: 2 miejsca, bit 5: 16,
// bit 6: 256). Bierzemy największy i wpisujemy jego kod w bity 0-1.
static unsigned int choose_ring_size(unsigned int reg) {
    unsigned char caps = r8(reg) >> 4;
    unsigned int code = (caps & 4) ? 2 : (caps & 2) ? 1 : 0;
    w8(reg, (unsigned char)((r8(reg) & ~3u) | code));
    return code == 2 ? 256 : code == 1 ? 16 : 2;
}

// ROZKAZ DO KODEKA ("verb"). 32 bity: adres kodeka (bity 28-31), numer widżetu (20-27),
// kod rozkazu i parametr (0-19). Odpowiedź: 32 bity. Zwraca 1, gdy odpowiedź przyszła.
static int codec_command(unsigned int codec, unsigned int node, unsigned int verb_and_payload, unsigned int* response) {
    commands_sent++;
    corb_write = (corb_write + 1) % corb_entries;       // Wskaźnik pokazuje OSTATNI zapisany wpis, więc najpierw krok
    corb[corb_write] = (codec << 28) | (node << 20) | (verb_and_payload & 0xFFFFF);
    w16(REG_CORBWP, (unsigned short)corb_write);

    unsigned long long deadline = now_ms() + 200;
    while ((r16(REG_RIRBWP) & 0xFF) == rirb_read) {
        if (now_ms() >= deadline) { commands_failed++; return 0; }
        __asm__ volatile("pause");
    }
    rirb_read = (rirb_read + 1) % rirb_entries;
    if (response) *response = rirb[rirb_read * 2];
    // Pokwitowanie odbioru: gasimy znaczniki "przyszła odpowiedź" i "przepełnienie" w rejestrze stanu
    // (kasuje je wpisanie jedynki). Nie używamy przerwań, ale emulowany kontroler liczy odpowiedzi
    // do progu z rejestru RINTCNT i po jego osiągnięciu WSTRZYMUJE wysyłanie rozkazów, dopóki tego nie zrobimy.
    w8(REG_RIRBSTS, 0x05);
    return 1;
}

// Najczęstszy rozkaz: "podaj parametr" (kod 0xF00, numer parametru w dolnych 8 bitach)
static unsigned int parameter(unsigned int codec, unsigned int node, unsigned int id) {
    unsigned int value = 0;
    codec_command(codec, node, 0xF0000 | id, &value);
    return value;
}

#define PARAM_VENDOR        0x00    // Producent i model kodeka
#define PARAM_NODE_COUNT    0x04    // Pierwszy numer podrzędnego widżetu (bity 16-23) i ich liczba (0-7)
#define PARAM_GROUP_TYPE    0x05    // Rodzaj grupy funkcji: 1 = dźwięk
#define PARAM_WIDGET_CAPS   0x09    // Rodzaj widżetu w bitach 20-23
#define PARAM_PCM           0x0A    // Obsługiwane częstotliwości (bity 0-11) i rozmiary próbek (16-20)
#define PARAM_PIN_CAPS      0x0C    // Możliwości gniazda: bit 4 = wyjście, bit 16 = ma włącznik wzmacniacza (EAPD)
#define PARAM_CONN_LENGTH   0x0E    // Ile wejść ma widżet (bit 7: długa postać numerów)
#define PARAM_OUT_AMP       0x12    // Wzmacniacz wyjściowy: liczba kroków (bity 8-14), krok "0 dB" (0-6), bit 31 = da się wyciszyć
#define VERB_GET_CONNECTION 0xF0200 // Podaj wejścia od numeru n (po cztery naraz)
#define VERB_GET_CONFIG     0xF1C00 // Podaj "ustawienie domyślne" gniazda: co to za gniazdo i gdzie jest

static const char* widget_kind(unsigned int type) {
    static const char* names[] = { "przetwornik do głośników (DAC)", "przetwornik z mikrofonu (ADC)", "mikser", "przełącznik",
                                   "gniazdo", "zasilanie", "pokrętło", "generator pisków" };
    return type < 8 ? names[type] : "własny producenta";
}

static const char* pin_device(unsigned int device) {
    static const char* names[] = { "wyjście liniowe", "głośnik", "słuchawki", "napęd CD", "wyjście cyfrowe (SPDIF)", "inne wyjście cyfrowe",
                                   "linia modemu", "słuchawka modemu", "wejście liniowe", "wejście dodatkowe", "mikrofon", "telefonia",
                                   "wejście cyfrowe (SPDIF)", "inne wejście cyfrowe", "zarezerwowane", "inne" };
    return names[device & 0xF];
}

// Wejścia widżetu: numery widżetów, z których może brać sygnał. Zwraca ich liczbę (najwyżej 'limit').
// Wpisów-zakresów (bit 7 wpisu: "od poprzedniego numeru do tego") nie rozwijamy; w naszych kodekach nie wystąpiły.
static int connections(unsigned int codec, unsigned int node, unsigned char* list, int limit) {
    unsigned int length = parameter(codec, node, PARAM_CONN_LENGTH);
    if (length & 0x80) return 0;                        // Długa postać (numery 16-bitowe): w małych kodekach nie występuje
    int count = (int)(length & 0x7F), stored = 0;
    for (int i = 0; i < count && stored < limit; i += 4) {
        unsigned int four = 0;
        if (!codec_command(codec, node, VERB_GET_CONNECTION | (unsigned int)i, &four)) break;
        for (int k = 0; k < 4 && i + k < count && stored < limit; k++) list[stored++] = (unsigned char)(four >> (8 * k));
    }
    return stored;
}

// DROGA DO GŁOŚNIKA: od gniazda wyjściowego idziemy "pod prąd", po wejściach, aż trafimy na
// przetwornik (DAC). Szukanie w głąb, najwyżej cztery kroki - tyle wystarcza w kodekach, które znamy.
// Zapisuje widżety na drodze od gniazda do przetwornika; zwraca długość drogi albo 0.
static int find_path(HdaCodec* c, unsigned int node, unsigned char* path, int depth) {
    if (depth >= HDA_PATH_MAX) return 0;
    path[depth] = (unsigned char)node;
    unsigned int index = node - c->first_widget;
    if (index >= c->widget_count) return 0;
    if (c->widgets[index].type == 0) return depth + 1;                      // Przetwornik: droga kompletna
    if (depth > 0 && c->widgets[index].type != 2 && c->widgets[index].type != 3) return 0;     // Po drodze wolno minąć tylko mikser lub przełącznik
    for (int i = 0; i < c->widgets[index].input_count; i++) {
        int length = find_path(c, c->widgets[index].inputs[i], path, depth + 1);
        if (length > 0) return length;
    }
    return 0;
}

static void describe_codec(unsigned int address) {
    HdaCodec* c = &hda_info.codecs[hda_info.codec_count];
    c->address = address;
    c->vendor = parameter(address, 0, PARAM_VENDOR);
    c->output_path_length = 0;
    c->widget_count = 0;
    kprintf("HD Audio: kodek pod adresem %u: producent 0x%04x, model 0x%04x\n", address, c->vendor >> 16, c->vendor & 0xFFFF);

    // Korzeń (widżet 0) wymienia "grupy funkcji"; szukamy grupy dźwiękowej (rodzaj 1)
    unsigned int groups = parameter(address, 0, PARAM_NODE_COUNT);
    unsigned int first_group = (groups >> 16) & 0xFF, group_count = groups & 0xFF, audio_group = 0;
    for (unsigned int g = first_group; g < first_group + group_count; g++) {
        if ((parameter(address, g, PARAM_GROUP_TYPE) & 0xFF) == 1) { audio_group = g; break; }
    }
    if (audio_group == 0) { kprintf("      brak grupy funkcji dźwiękowych - pomijam\n"); return; }

    unsigned int widgets = parameter(address, audio_group, PARAM_NODE_COUNT);
    c->audio_group = audio_group;
    c->first_widget = (widgets >> 16) & 0xFF;
    c->widget_count = widgets & 0xFF;
    if (c->widget_count > HDA_WIDGETS_MAX) c->widget_count = HDA_WIDGETS_MAX;
    kprintf("      grupa dźwiękowa: widżet %u; klocków: %u (numery 0x%02x-0x%02x)\n", audio_group, c->widget_count,
            c->first_widget, c->first_widget + c->widget_count - 1);

    // Pierwsze przejście: rodzaj każdego klocka, jego wejścia, a dla gniazd - co to za gniazdo
    for (unsigned int i = 0; i < c->widget_count; i++) {
        HdaWidget* w = &c->widgets[i];
        unsigned int node = c->first_widget + i;
        w->caps = parameter(address, node, PARAM_WIDGET_CAPS);
        w->type = (w->caps >> 20) & 0xF;
        w->input_count = (unsigned char)connections(address, node, w->inputs, HDA_INPUTS_MAX);
        w->config = 0;
        w->pin_caps = 0;
        if (w->type == 4) {
            codec_command(address, node, VERB_GET_CONFIG, &w->config);
            w->pin_caps = parameter(address, node, PARAM_PIN_CAPS);
        }
    }

    // Wypisujemy tylko klocki, które coś znaczą dla odtwarzania: przetworniki i gniazda z czymś podłączonym
    for (unsigned int i = 0; i < c->widget_count; i++) {
        HdaWidget* w = &c->widgets[i];
        unsigned int node = c->first_widget + i;
        if (w->type == 0) {
            unsigned int pcm = parameter(address, node, PARAM_PCM);
            if (pcm == 0) pcm = parameter(address, audio_group, PARAM_PCM);         // Klocek bez własnych danych dziedziczy po grupie
            kprintf("      0x%02x %s: %s%s%spróbki %s\n", node, widget_kind(w->type), (pcm & (1 << 5)) ? "44,1 kHz " : "", (pcm & (1 << 6)) ? "48 kHz " : "",
                    (w->caps & 1) ? "stereo, " : "mono, ", (pcm & (1 << 17)) ? "16-bitowe" : "inne niż 16-bitowe");
        } else if (w->type == 4) {
            unsigned int connectivity = w->config >> 30;                            // 1 = nic nie jest podłączone do tego gniazda
            if (connectivity == 1) continue;
            kprintf("      0x%02x %s: %s%s%s; wejścia:", node, widget_kind(w->type), pin_device((w->config >> 20) & 0xF),
                    connectivity == 2 ? " (wbudowane na stałe)" : "", (w->pin_caps & (1 << 16)) ? ", ma włącznik wzmacniacza" : "");
            for (int k = 0; k < w->input_count; k++) kprintf(" 0x%02x", w->inputs[k]);
            kprintf("\n");
        }
    }

    // Drugie przejście: droga do pierwszego wyjścia, na którym ma sens grać. Kolejność: głośnik, słuchawki, wyjście liniowe.
    static const unsigned int wanted[3] = { 1, 2, 0 };
    for (int pass = 0; pass < 3 && c->output_path_length == 0; pass++) {
        for (unsigned int i = 0; i < c->widget_count && c->output_path_length == 0; i++) {
            HdaWidget* w = &c->widgets[i];
            if (w->type != 4 || (w->config >> 30) == 1 || ((w->config >> 20) & 0xF) != wanted[pass]) continue;
            if (!(w->pin_caps & (1 << 4))) continue;                                // Gniazdo nie umie być wyjściem
            c->output_path_length = find_path(c, c->first_widget + i, c->output_path, 0);
        }
    }
    if (c->output_path_length > 0) {
        kprintf("      droga dźwięku (%s):", pin_device((c->widgets[c->output_path[0] - c->first_widget].config >> 20) & 0xF));
        for (int i = c->output_path_length - 1; i >= 0; i--) kprintf(" 0x%02x%s", c->output_path[i], i > 0 ? " ->" : "");
        kprintf("\n");
    } else kprintf("      nie znalazłem drogi od przetwornika do głośnika, słuchawek ani wyjścia liniowego\n");
    hda_info.codec_count++;
}

void hda_init() {
    hda_info.present = 0;
    hda_info.codec_count = 0;
    hda_pci = pci_find_class(0x040300);         // Klasa 4 (multimedia), podklasa 3 (HD Audio)
    if (hda_pci == 0) { kprintf("HD Audio: nie ma takiego kontrolera\n"); return; }
    pci_claim(hda_pci, "HD Audio");
    u64 bar = pci_bar(hda_pci, 0, 0);
    pci_enable(hda_pci, 0x06);
    regs = (volatile unsigned char*)vmm_map_device(bar, 0x4000);
    if (regs == 0) { kprintf("HD Audio: nie udało się zmapować rejestrów\n"); return; }

    // 1. RESET. Gasimy bit CRST, czekamy, aż kontroler to potwierdzi, zapalamy z powrotem. Po wyjściu
    //    z resetu kodeki potrzebują chwili (specyfikacja: co najmniej 521 mikrosekund), żeby się zgłosić.
    w32(REG_GCTL, r32(REG_GCTL) & ~1u);
    unsigned long long deadline = now_ms() + 100;
    while ((r32(REG_GCTL) & 1) && now_ms() < deadline) __asm__ volatile("pause");
    wait_ms(1);
    w32(REG_GCTL, r32(REG_GCTL) | 1);
    deadline = now_ms() + 100;
    while (!(r32(REG_GCTL) & 1) && now_ms() < deadline) __asm__ volatile("pause");
    if (!(r32(REG_GCTL) & 1)) { kprintf("HD Audio: kontroler nie wyszedł z resetu\n"); return; }
    wait_ms(10);

    unsigned short gcap = r16(REG_GCAP);
    unsigned short present = r16(REG_STATESTS);
    hda_info.output_streams = (gcap >> 12) & 0xF;
    hda_info.input_streams = (gcap >> 8) & 0xF;
    kprintf("HD Audio: kontroler %04x:%04x na magistrali PCI %u:%u.%u, rejestry %p; wersja %u.%u\n", hda_pci->vendor, hda_pci->device,
            hda_pci->bus, hda_pci->slot, hda_pci->func, (void*)bar, r8(REG_VMAJ), r8(REG_VMIN));
    kprintf("      strumieni wyjściowych %u, wejściowych %u; kodeki zgłosiły się pod adresami:", hda_info.output_streams, hda_info.input_streams);
    for (int i = 0; i < 15; i++) if (present & (1 << i)) kprintf(" %d", i);
    kprintf("%s\n", present ? "" : " (żaden)");
    if (present == 0) return;

    // 2. PIERŚCIENIE. Oba w jednej stronie pamięci spod 4 GB: rozkazy na początku (256 x 4 bajty),
    //    odpowiedzi od połowy (256 x 8 bajtów).
    uptr ring_physical = pmm_alloc_frame_low();
    if (!ring_physical) { kprintf("HD Audio: brak pamięci na pierścienie\n"); return; }
    unsigned char* page = (unsigned char*)P2V(ring_physical);
    for (int i = 0; i < 4096; i++) page[i] = 0;
    corb = (volatile unsigned int*)page;
    rirb = (volatile unsigned int*)(page + 2048);

    w32(REG_INTCTL, 0);                                 // Żadnych przerwań: odpowiedzi odbieramy sami
    w8(REG_CORBCTL, 0);                                 // Oba pierścienie stop, zanim ruszymy wskaźniki
    w8(REG_RIRBCTL, 0);
    corb_entries = choose_ring_size(REG_CORBSIZE);
    rirb_entries = choose_ring_size(REG_RIRBSIZE);
    w32(REG_CORBLBASE, (unsigned int)ring_physical);
    w32(REG_CORBUBASE, 0);
    w32(REG_RIRBLBASE, (unsigned int)ring_physical + 2048);
    w32(REG_RIRBUBASE, 0);
    w16(REG_CORBRP, 0x8000);                            // Zerowanie wskaźnika odczytu: zapal bit 15...
    deadline = now_ms() + 50;
    while (!(r16(REG_CORBRP) & 0x8000) && now_ms() < deadline) __asm__ volatile("pause");
    w16(REG_CORBRP, 0);                                 // ...i zgaś. Każde czekanie ma limit: nie każdy kontroler potwierdza oba kroki
    deadline = now_ms() + 50;
    while ((r16(REG_CORBRP) & 0x8000) && now_ms() < deadline) __asm__ volatile("pause");
    w16(REG_CORBWP, 0);
    w16(REG_RIRBWP, 0x8000);                            // Tu bit 15 gaśnie sam
    w16(REG_RINTCNT, 1);
    corb_write = 0;
    rirb_read = 0;
    // Start: bit 1. Bit 0 ("zgłaszaj nadejście odpowiedzi") też zapalamy, choć przerwań nie chcemy:
    // prawdziwe przerwanie i tak nie wyjdzie poza kontroler, bo rejestr INTCTL jest wyzerowany,
    // a bez tego bitu znacznik w rejestrze stanu nigdy się nie zapala - i nie ma czego kwitować.
    w8(REG_RIRBCTL, 3);
    w8(REG_CORBCTL, 2);

    // 3. KODEKI. Pierwszy rozkaz do każdego: "kim jesteś?" - parametr 0 widżetu 0.
    for (unsigned int address = 0; address < 15 && hda_info.codec_count < HDA_CODECS_MAX; address++) {
        if (present & (1u << address)) describe_codec(address);
    }
    hda_info.present = 1;
    kprintf("HD Audio: rozkazów do kodeków wysłano %u, bez odpowiedzi %u; na tym etapie nic jeszcze nie gra\n", commands_sent, commands_failed);
}

void hda_report() {
    if (!hda_info.present) { kprintf("[%u] HD Audio: brak uruchomionego kontrolera\n", global_ticks); return; }
    kprintf("[%u] HD Audio: kodeków %u; rozkazów wysłano %u, bez odpowiedzi %u\n", global_ticks, hda_info.codec_count, commands_sent, commands_failed);
    for (unsigned int n = 0; n < hda_info.codec_count; n++) {
        HdaCodec* c = &hda_info.codecs[n];
        kprintf("      kodek %u (0x%04x:0x%04x), klocków %u, droga dźwięku:", c->address, c->vendor >> 16, c->vendor & 0xFFFF, c->widget_count);
        if (c->output_path_length == 0) kprintf(" brak");
        for (int i = c->output_path_length - 1; i >= 0; i--) kprintf(" 0x%02x%s", c->output_path[i], i > 0 ? " ->" : "");
        kprintf("\n");
    }
}
