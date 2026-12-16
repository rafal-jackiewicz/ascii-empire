// --- PLIK: src/hda.c ---
// KARTA DŹWIĘKOWA HD AUDIO. Część pierwsza (rozdział 13.5): uruchomić kontroler, znaleźć kodeki,
// zapytać każdy o budowę i wyznaczyć drogę, którą dźwięk dojdzie do głośnika.
// Część druga (rozdział 13.6, niżej): ustawić kodek, uruchomić strumień próbek - grać.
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
int hda_prefer_headphones = 0;       // Ustawia main.c z parametru startowego "sluchawki"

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
    // Parametr startowy "sluchawki" (rozdział 13.6) stawia słuchawki przed głośnikiem: druga droga do
    // sprawdzenia, gdy wbudowany głośnik milczy.
    static const unsigned int speaker_first[3] = { 1, 2, 0 }, headphones_first[3] = { 2, 1, 0 };
    const unsigned int* wanted = hda_prefer_headphones ? headphones_first : speaker_first;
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

// =====================================================================
// CZĘŚĆ DRUGA (rozdział 13.6): granie
// =====================================================================
// Żeby z głośnika popłynął dźwięk, trzeba ustawić OBA światy:
//   KODEK      - obudzić klocki na drodze dźwięku, powiedzieć przetwornikowi, jakiego formatu próbek
//                ma się spodziewać i z którego strumienia je brać, ustawić głośność, odciszyć wyjście,
//                włączyć wzmacniacz;
//   KONTROLER  - dać mu listę buforów z próbkami i uruchomić strumień wyjściowy.
// Strumień i przetwornik łączy NUMER STRUMIENIA: kontroler oznacza nim wysyłane próbki,
// przetwornik odbiera tylko te, które mają jego numer.

#define VERB_SET_POWER      0x70500     // Stan zasilania klocka: 0 = pracuje (D0)
#define VERB_SET_STREAM     0x70600     // Numer strumienia (bity 4-7) i pierwszego kanału (0-3)
#define VERB_SET_PIN        0x70700     // Gniazdo: bit 6 = wyjście włączone, bit 7 = wzmacniacz słuchawkowy
#define VERB_SET_EAPD       0x70C00     // Bit 1 = włącz zewnętrzny wzmacniacz (głośniki laptopa)
#define VERB_SET_SELECT     0x70100     // Przełącznik: które wejście wybrać
#define VERB_SET_FORMAT     0x20000     // Format próbek przetwornika (16 bitów parametru)
#define VERB_SET_AMP        0x30000     // Wzmacniacz (16 bitów parametru, opis niżej)

#define HDA_STREAM_TAG  1               // Numer naszego strumienia (od 1; 0 znaczy "żaden")
#define HDA_FORMAT      0x0011          // 48 kHz, 16 bitów, 2 kanały: bity 4-6 = 001 (16 bitów), bity 0-3 = liczba kanałów minus 1
#define HDA_BUFFERS     32              // Tyle buforów w kole...
#define HDA_FRAMES      1024            // ...po tyle ramek stereo (4096 bajtów: strona pamięci)

// Pozycja listy buforów strumienia: 16 bajtów
typedef struct {
    u64 address;                        // Adres FIZYCZNY bufora
    unsigned int length;                // Długość w BAJTACH
    unsigned int flags;                 // Bit 0: zgłoś przerwanie po tym buforze (nie używamy)
} __attribute__((packed)) HdaBufferEntry;

int hda_ready = 0;                      // 1 = kodek ustawiony, strumień gotowy do grania
static HdaCodec* play_codec = 0;
static unsigned int stream_base = 0;    // Przesunięcie rejestrów naszego strumienia wyjściowego
static HdaBufferEntry* buffer_list = 0;
static short* play_buffers[HDA_BUFFERS];
static unsigned int write_index = 0;
static int stream_running = 0;
static unsigned int buffers_filled = 0, output_gain = 0, output_gain_steps = 0;
static unsigned int output_dac = 0, output_caps = 0;    // Przetwornik, którym gramy, i opis jego wzmacniacza
static int volume_level = HDA_VOLUME_DEFAULT;           // 0 (cisza) - 10 (pełna siła przetwornika)

// REJESTRY STRUMIENIA (każdy strumień ma własny zestaw po 0x20 bajtów, pierwszy pod 0x80;
// najpierw idą strumienie wejściowe, po nich wyjściowe)
#define SD_CTL      0x00    // 24 bity: bit 0 = reset, bit 1 = graj; numer strumienia w bitach 20-23
#define SD_STS      0x03    // 8 bitów: znaczniki zgłoszeń (kasowane wpisaniem 1)
#define SD_LPIB     0x04    // Pozycja w kole buforów, w bajtach - po niej poznajemy, który bufor właśnie gra
#define SD_CBL      0x08    // Długość całego koła w bajtach
#define SD_LVI      0x0C    // Numer ostatniej pozycji listy
#define SD_FMT      0x12    // Format próbek - ten sam kod co w przetworniku
#define SD_BDPL     0x18    // Adres listy buforów
#define SD_BDPU     0x1C

// Wzmacniacz. Parametr 16-bitowy: bit 15 = wyjściowy, bit 14 = wejściowy, bity 13 i 12 = kanał lewy i prawy,
// bity 8-11 = numer wejścia (dla wzmacniaczy wejściowych), bit 7 = wycisz, bity 0-6 = krok głośności.
static void set_output_amp(unsigned int codec, unsigned int node, unsigned int gain, int mute) {
    codec_command(codec, node, VERB_SET_AMP | 0xB000 | (mute ? 0x80 : 0) | (gain & 0x7F), 0);
}
static void set_input_amp(unsigned int codec, unsigned int node, unsigned int index, unsigned int gain) {
    codec_command(codec, node, VERB_SET_AMP | 0x7000 | ((index & 0xF) << 8) | (gain & 0x7F), 0);
}

// Możliwości wzmacniacza wyjściowego klocka; klocek bez własnych danych dziedziczy po grupie dźwiękowej
static unsigned int output_amp_caps(HdaCodec* c, unsigned int node) {
    HdaWidget* w = &c->widgets[node - c->first_widget];
    if (!(w->caps & (1 << 2))) return 0;                                // Bit 2: klocek ma wzmacniacz wyjściowy
    unsigned int caps = (w->caps & (1 << 3)) ? parameter(c->address, node, PARAM_OUT_AMP) : 0;      // Bit 3: ma własny opis wzmacniacza
    return caps ? caps : parameter(c->address, c->audio_group, PARAM_OUT_AMP);
}

// GŁOŚNOŚĆ. Kroki wzmacniacza to nie procenty, tylko DECYBELE. Opis wzmacniacza (32 bity) mówi:
//   bity 0-6   - numer kroku, przy którym wzmacniacz niczego nie zmienia (0 dB),
//   bity 8-14  - numer ostatniego kroku,
//   bity 16-22 - wielkość kroku: (wartość + 1) ćwiartek decybela,
//   bit 31     - czy wzmacniacz umie wyciszać.
// Nasza skala: poziom 10 = 0 dB, każdy poziom niżej to 3 dB mniej, poziom 0 = wyciszenie.
static unsigned int volume_quarters = 0;                // O ile ćwiartek dB jesteśmy poniżej 0 dB (do raportu)
static void apply_volume(unsigned int codec) {
    if (!output_caps) return;
    unsigned int zero_db = output_caps & 0x7F, quarter_step = ((output_caps >> 16) & 0x7F) + 1;
    output_gain_steps = (output_caps >> 8) & 0x7F;
    unsigned int down = (unsigned int)(HDA_VOLUME_MAX - volume_level) * 3 * 4 / quarter_step;      // Tyle kroków w dół od 0 dB
    output_gain = down > zero_db ? 0 : zero_db - down;
    if (output_gain > output_gain_steps) output_gain = output_gain_steps;
    if (volume_level == 0) output_gain = 0;                 // Nie każdy wzmacniacz umie wyciszać - wtedy chociaż najniższy krok
    volume_quarters = (zero_db - output_gain) * quarter_step;
    set_output_amp(codec, output_dac, output_gain, volume_level == 0);
}

int hda_set_volume(int level) {
    if (level < 0) level = 0;
    if (level > HDA_VOLUME_MAX) level = HDA_VOLUME_MAX;
    volume_level = level;
    if (hda_ready && play_codec) {
        apply_volume(play_codec->address);
        if (volume_level == 0) kprintf("[%u] HD Audio: głośność 0 z %d: wyciszone (krok 0 z %u)\n", global_ticks, HDA_VOLUME_MAX, output_gain_steps);
        else kprintf("[%u] HD Audio: głośność %d z %d: krok %u z %u, czyli %u,%02u dB poniżej pełnej siły\n", global_ticks, volume_level, HDA_VOLUME_MAX,
                     output_gain, output_gain_steps, volume_quarters / 4, (volume_quarters % 4) * 25);
    }
    return volume_level;
}

// KODEK: idziemy po drodze dźwięku od przetwornika do gniazda i ustawiamy każdy klocek
static int setup_codec(HdaCodec* c) {
    unsigned int a = c->address;
    int length = c->output_path_length;
    unsigned int dac = c->output_path[length - 1], pin = c->output_path[0];

    codec_command(a, c->audio_group, VERB_SET_POWER | 0, 0);            // Cała grupa dźwiękowa: pracuj
    wait_ms(10);
    for (int i = 0; i < length; i++) codec_command(a, c->output_path[i], VERB_SET_POWER | 0, 0);

    // Przetwornik: format i numer strumienia - MUSZĄ się zgadzać z tym, co ustawimy w kontrolerze
    if (!codec_command(a, dac, VERB_SET_FORMAT | HDA_FORMAT, 0)) return 0;
    codec_command(a, dac, VERB_SET_STREAM | (HDA_STREAM_TAG << 4), 0);

    // Głośność: wzmacniacz przetwornika (patrz apply_volume wyżej)
    output_dac = dac;
    output_caps = output_amp_caps(c, dac);
    apply_volume(a);

    // Wszystkie klocki drogi poza przetwornikiem (miksery, przełączniki, na końcu gniazdo): wybierz wejście, którym idzie nasza droga, i je odcisz
    for (int i = length - 2; i >= 0; i--) {
        unsigned int node = c->output_path[i], from = c->output_path[i + 1];
        HdaWidget* w = &c->widgets[node - c->first_widget];
        unsigned int index = 0;
        for (int k = 0; k < w->input_count; k++) if (w->inputs[k] == from) index = (unsigned int)k;
        if (w->input_count > 1 && w->type != 2) codec_command(a, node, VERB_SET_SELECT | index, 0);     // Mikser miesza wszystko, reszta wybiera jedno
        if (w->caps & (1 << 1)) set_input_amp(a, node, index, 0);       // Bit 1: klocek ma wzmacniacze wejściowe
        if (i > 0 && (w->caps & (1 << 2))) set_output_amp(a, node, (output_amp_caps(c, node) >> 8) & 0x7F, 0);
    }

    // Gniazdo: włącz wyjście, odcisz, włącz wzmacniacz głośników
    HdaWidget* p = &c->widgets[pin - c->first_widget];
    int headphones = ((p->config >> 20) & 0xF) == 2;
    codec_command(a, pin, VERB_SET_PIN | 0x40 | (headphones ? 0x80 : 0), 0);
    if (p->caps & (1 << 2)) set_output_amp(a, pin, (output_amp_caps(c, pin) >> 8) & 0x7F, 0);
    if (p->pin_caps & (1 << 16)) codec_command(a, pin, VERB_SET_EAPD | 0x02, 0);
    return 1;
}

// KONTROLER: reset strumienia, lista buforów, format, numer strumienia. Jeszcze bez "graj".
static int setup_stream() {
    stream_base = 0x80 + 0x20 * hda_info.input_streams;                 // Pierwszy strumień WYJŚCIOWY leży za wejściowymi
    w8(stream_base + SD_CTL, 0);                                        // Stop
    w8(stream_base + SD_CTL, 1);                                        // Reset: zapal bit 0, poczekaj na potwierdzenie...
    unsigned long long deadline = now_ms() + 50;
    while (!(r8(stream_base + SD_CTL) & 1) && now_ms() < deadline) __asm__ volatile("pause");
    w8(stream_base + SD_CTL, 0);                                        // ...zgaś i znów poczekaj
    deadline = now_ms() + 50;
    while ((r8(stream_base + SD_CTL) & 1) && now_ms() < deadline) __asm__ volatile("pause");

    uptr list_physical = pmm_alloc_frame_low();
    if (!list_physical) return 0;
    buffer_list = (HdaBufferEntry*)P2V(list_physical);
    for (int i = 0; i < HDA_BUFFERS; i++) {
        uptr physical = pmm_alloc_frame_low();
        if (!physical) return 0;
        play_buffers[i] = (short*)P2V(physical);
        for (int k = 0; k < HDA_FRAMES * 2; k++) play_buffers[i][k] = 0;        // Cisza na start
        buffer_list[i].address = physical;
        buffer_list[i].length = HDA_FRAMES * 4;
        buffer_list[i].flags = 0;
    }
    w32(stream_base + SD_CBL, HDA_BUFFERS * HDA_FRAMES * 4);
    w16(stream_base + SD_LVI, HDA_BUFFERS - 1);
    w16(stream_base + SD_FMT, HDA_FORMAT);
    w32(stream_base + SD_BDPL, (unsigned int)list_physical);
    w32(stream_base + SD_BDPU, 0);
    w8(stream_base + SD_CTL + 2, (unsigned char)(HDA_STREAM_TAG << 4));  // Numer strumienia: bity 20-23, czyli górna połowa trzeciego bajtu
    w8(stream_base + SD_STS, 0x1C);                                     // Kasujemy stare zgłoszenia
    return 1;
}

static void hda_playback_init() {
    for (unsigned int n = 0; n < hda_info.codec_count && play_codec == 0; n++) {
        if (hda_info.codecs[n].output_path_length > 0) play_codec = &hda_info.codecs[n];
    }
    if (play_codec == 0) { kprintf("HD Audio: żaden kodek nie ma drogi do głośnika - nie gramy\n"); return; }
    if (hda_info.output_streams == 0) { kprintf("HD Audio: kontroler nie ma strumieni wyjściowych\n"); return; }
    if (!setup_codec(play_codec)) { kprintf("HD Audio: kodek nie przyjął formatu próbek\n"); return; }
    if (!setup_stream()) { kprintf("HD Audio: brak pamięci na bufory strumienia\n"); return; }
    hda_ready = 1;
    kprintf("HD Audio: gotowy do grania: kodek %u, przetwornik 0x%02x -> gniazdo 0x%02x, 48000 Hz, 16 bitów, stereo\n",
            play_codec->address, play_codec->output_path[play_codec->output_path_length - 1], play_codec->output_path[0]);
    kprintf("      głośność %d z %d: krok %u z %u (krok = %u,%02u dB), czyli %u,%02u dB poniżej pełnej siły przetwornika\n", volume_level, HDA_VOLUME_MAX,
            output_gain, output_gain_steps, (((output_caps >> 16) & 0x7F) + 1) / 4, ((((output_caps >> 16) & 0x7F) + 1) % 4) * 25,
            volume_quarters / 4, (volume_quarters % 4) * 25);
    kprintf("      strumień wyjściowy nr %u (rejestry +0x%02x), koło %u buforów po %u ramek; bez przerwań - wątek orkiestry zagląda co tyknięcie\n",
            HDA_STREAM_TAG, stream_base, HDA_BUFFERS, HDA_FRAMES);
}

// STRUMIEŃ. Kontroler HD Audio chodzi po kole buforów BEZ KOŃCA - nie ma tu "ostatniego dozwolonego
// bufora" jak w karcie AC'97. Naszym zadaniem jest iść przed nim i wypełniać bufory, zanim do nich dotrze.
// Gdzie jest? Rejestr LPIB podaje pozycję w kole w bajtach.
#define HDA_AHEAD 6                     // Tyle buforów trzymamy przed kontrolerem (ok. 128 ms)

void hda_stream_fill(void (*fill)(short* frames, int count)) {
    if (!hda_ready) return;
    unsigned int playing = stream_running ? (r32(stream_base + SD_LPIB) / (HDA_FRAMES * 4)) % HDA_BUFFERS : 0;
    if (!stream_running) write_index = 0;
    while (((write_index - playing) & (HDA_BUFFERS - 1)) < HDA_AHEAD) {
        fill(play_buffers[write_index], HDA_FRAMES);
        write_index = (write_index + 1) & (HDA_BUFFERS - 1);
        buffers_filled++;
    }
    if (!stream_running) {
        w8(stream_base + SD_CTL, 2);                                    // Graj
        stream_running = 1;
    }
}

unsigned int hda_position() { return hda_ready ? r32(stream_base + SD_LPIB) : 0; }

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
    kprintf("HD Audio: rozkazów do kodeków wysłano %u, bez odpowiedzi %u\n", commands_sent, commands_failed);
    hda_playback_init();                                // Rozdział 13.6: ustaw kodek i strumień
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
    if (hda_ready) kprintf("      granie: bufory wypełnione %u, pozycja w kole %u bajtów, strumień %s; głośność %d z %d (krok %u z %u)\n",
                           buffers_filled, hda_position(), stream_running ? "gra" : "czeka", volume_level, HDA_VOLUME_MAX, output_gain, output_gain_steps);
}
