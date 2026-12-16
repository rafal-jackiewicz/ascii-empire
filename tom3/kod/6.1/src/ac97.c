// --- PLIK: src/ac97.c ---
// Orkiestra Dworska. Głośniczek PC z tomu 1 umiał jedno: włączyć albo wyłączyć falę prostokątną
// o zadanej częstotliwości. Karta dźwiękowa odtwarza PRÓBKI: liczby opisujące wychylenie
// membrany głośnika 48 tysięcy razy na sekundę. Z takich liczb da się złożyć każdy dźwięk.
//
// Karta sama pobiera próbki z pamięci (DMA, jak dysk w tomie 2 i kontroler USB w rozdziale 3).
// My przygotowujemy LISTĘ BUFORÓW i mówimy, do którego wolno jej dojść.

#include "io.h"
#include "kprintf.h"
#include "timer.h"
#include "pci.h"
#include "pmm.h"
#include "vmm.h"
#include "hpet.h"
#include "irqchip.h"
#include "ac97.h"

int ac97_ready = 0;
unsigned int ac97_rate = 0;

static int pci_bus, pci_slot;
static unsigned short mixer_port, bus_port;         // Początki dwóch zakresów portów
static unsigned char interrupt_line;
static unsigned int vendor_id;
static int variable_rate;

static Ac97BufferEntry* buffer_list;                // Lista 32 pozycji (jedna strona pamięci)...
static unsigned int buffer_list_physical;
static short* buffers[AC97_BUFFERS];                // ...i 32 bufory po 1024 ramki stereo
static unsigned int buffers_physical[AC97_BUFFERS];

static unsigned int interrupt_count, buffers_played;

// Skróty: rejestry miksera mają 16 bitów; rejestry przesyłania - różnie
static unsigned short mixer_read(int reg)               { return port_word_in(mixer_port + reg); }
static void mixer_write(int reg, unsigned short value)  { port_word_out(mixer_port + reg, value); }

static void port_long_out(unsigned short port, unsigned int value) {
    __asm__ volatile("outl %0, %1" : : "a" (value), "Nd" (port));
}
static unsigned int port_long_in(unsigned short port) {
    unsigned int value;
    __asm__ volatile("inl %1, %0" : "=a" (value) : "Nd" (port));
    return value;
}

static void wait_ms(unsigned int milliseconds) {
    if (hpet_present) hpet_wait_us(milliseconds * 1000);
    else { unsigned int until = global_ticks + milliseconds / 10 + 1; while ((int)(global_ticks - until) < 0) __asm__ volatile("pause"); }
}

// Karty AC'97 wbudowane w mostki Intela, które rozpoznajemy po numerach producenta i urządzenia.
// Sprawdziliśmy tylko pierwszą - tę, którą emuluje QEMU. Pozostałe mają według dokumentacji ten sam
// układ rejestrów, ale uczciwie: na żadnej z nich ten kod nie był uruchomiony.
static int find_card() {
    static const unsigned short known[] = { 0x2415, 0x2425, 0x2445, 0x2485, 0x24C5, 0x24D5 };
    for (int bus = 0; bus < 256; bus++) {
        for (int slot = 0; slot < 32; slot++) {
            unsigned int id = pci_config_read(bus, slot, 0, 0);
            if (id == 0xFFFFFFFF || (id & 0xFFFF) != 0x8086) continue;
            // Klasa 0x04 (multimedia), podklasa 0x01 (dźwięk) - ale tę klasę mają też karty innych standardów,
            // dlatego dodatkowo sprawdzamy numer urządzenia
            if ((pci_config_read(bus, slot, 0, 0x08) >> 16) != 0x0401) continue;
            for (unsigned int i = 0; i < sizeof(known) / sizeof(known[0]); i++) {
                if ((id >> 16) == known[i]) { pci_bus = bus; pci_slot = slot; return 1; }
            }
        }
    }
    return 0;
}

// PRZERWANIE: karta skończyła bufor (albo doszła do ostatniego dozwolonego)
static int ac97_interrupt(void) {
    if (!ac97_ready) return 0;
    unsigned short status = port_word_in(bus_port + AC97_PO_STATUS);
    if (!(status & 0x1C)) return 0;                 // Żaden z bitów zgłoszeń - to nie my (linia bywa wspólna)
    port_word_out(bus_port + AC97_PO_STATUS, status & 0x1C);    // Zgłoszenia gasi się wpisaniem jedynek
    interrupt_count++;
    if (status & 0x08) buffers_played++;
    return 0;
}

void ac97_init() {
    if (!find_card()) {
        kprintf("Dźwięk: nie ma karty AC'97 - zostaje głośniczek z tomu 1\n");
        return;
    }
    // Tym razem rejestry to PORTY, nie pamięć: bit 0 rejestru BAR równy 1 oznacza adres portu.
    // Zgoda na porty to bit 0 rejestru poleceń PCI; zgoda na samodzielny dostęp do RAM-u - bit 2.
    unsigned int bar0 = pci_config_read(pci_bus, pci_slot, 0, 0x10), bar1 = pci_config_read(pci_bus, pci_slot, 0, 0x14);
    if (!(bar0 & 1) || !(bar1 & 1)) { kprintf("Dźwięk: karta AC'97 nie podaje portów - nie umiem z nią rozmawiać\n"); return; }
    mixer_port = (unsigned short)(bar0 & ~3u);
    bus_port = (unsigned short)(bar1 & ~3u);
    interrupt_line = pci_config_read(pci_bus, pci_slot, 0, 0x3C) & 0xFF;
    pci_config_write(pci_bus, pci_slot, 0, 0x04, pci_config_read(pci_bus, pci_slot, 0, 0x04) | 0x05);

    // 1. Budzimy przetwornik: wyjście z "zimnego resetu" i czekanie na bit gotowości
    port_long_out(bus_port + AC97_GLOBAL_CONTROL, 0x00000002);
    for (int i = 0; i < 1000 && !(port_long_in(bus_port + AC97_GLOBAL_STATUS) & 0x100); i++) wait_ms(1);
    if (!(port_long_in(bus_port + AC97_GLOBAL_STATUS) & 0x100)) { kprintf("Dźwięk: przetwornik AC'97 nie zgłosił gotowości\n"); return; }

    // 2. Mikser: ustawienia fabryczne, potem głośność. W AC'97 liczby głośności to TŁUMIENIE:
    //    zero znaczy "najgłośniej", a bit 15 wycisza. Po resecie wszystko jest wyciszone.
    mixer_write(AC97_RESET, 1);
    mixer_write(AC97_MASTER_VOLUME, 0x0000);
    mixer_write(AC97_PCM_VOLUME, 0x0808);
    vendor_id = ((unsigned int)mixer_read(AC97_VENDOR_ID1) << 16) | mixer_read(AC97_VENDOR_ID2);

    // 3. Częstotliwość próbkowania. Podstawowy AC'97 gra wyłącznie 48000 Hz; nowsze przetworniki
    //    pozwalają ją zmieniać - trzeba to włączyć, wpisać życzenie i ODCZYTAĆ, co naprawdę ustawiono.
    variable_rate = mixer_read(AC97_EXT_AUDIO_ID) & 1;
    if (variable_rate) {
        mixer_write(AC97_EXT_AUDIO_CTRL, mixer_read(AC97_EXT_AUDIO_CTRL) | 1);
        mixer_write(AC97_DAC_RATE, AC97_RATE);
        ac97_rate = mixer_read(AC97_DAC_RATE);
    } else {
        ac97_rate = 48000;
    }

    // 4. Pamięć: lista buforów i same bufory. Karta dostaje adresy FIZYCZNE.
    buffer_list_physical = pmm_alloc_frame();
    if (buffer_list_physical == 0) { kprintf("Dźwięk: brak pamięci na listę buforów\n"); return; }
    buffer_list = (Ac97BufferEntry*)P2V(buffer_list_physical);
    for (int i = 0; i < AC97_BUFFERS; i++) {
        buffers_physical[i] = pmm_alloc_frame();
        if (buffers_physical[i] == 0) { kprintf("Dźwięk: brak pamięci na bufory\n"); return; }
        buffers[i] = (short*)P2V(buffers_physical[i]);
        for (int k = 0; k < AC97_FRAMES * 2; k++) buffers[i][k] = 0;           // Cisza
        buffer_list[i].address = buffers_physical[i];
        buffer_list[i].samples = AC97_FRAMES * 2;                              // Dwie próbki na ramkę stereo
        buffer_list[i].flags = 0;
    }

    // 5. Kanał odtwarzania: reset, adres listy, przerwanie
    port_byte_out(bus_port + AC97_PO_CONTROL, 0x02);
    for (int i = 0; i < 100 && (port_byte_in(bus_port + AC97_PO_CONTROL) & 0x02); i++) wait_ms(1);
    port_long_out(bus_port + AC97_PO_BDBAR, buffer_list_physical);
    ac97_ready = 1;
    irq_attach(interrupt_line, ac97_interrupt, "karta dźwiękowa (AC'97)");
    ac97_report();
}

void ac97_report() {
    if (!ac97_ready) { kprintf("[%u] Dźwięk: brak karty AC'97 (uruchom QEMU z -device AC97)\n", global_ticks); return; }
    unsigned short status = port_word_in(bus_port + AC97_PO_STATUS);
    kprintf("[%u] Dźwięk: karta AC'97 na magistrali PCI %d:%d, porty miksera od 0x%04x, przesyłania od 0x%04x, linia przerwań %u\n",
            global_ticks, pci_bus, pci_slot, mixer_port, bus_port, interrupt_line);
    kprintf("      przetwornik o numerze 0x%08x, częstotliwość %u Hz (%s), głośność główna 0x%04x, strumienia 0x%04x\n",
            vendor_id, ac97_rate,
            variable_rate ? "zmienna" : "stała", mixer_read(AC97_MASTER_VOLUME), mixer_read(AC97_PCM_VOLUME));
    kprintf("      odtwarzanie: %s, bufor nr %u z %u do %u, przerwań %u, odtworzonych buforów %u\n",
            (status & 1) ? "stoi" : "GRA", port_byte_in(bus_port + AC97_PO_CIV), AC97_BUFFERS,
            port_byte_in(bus_port + AC97_PO_LVI), interrupt_count, buffers_played);
}

// Przybliżenie sinusa na liczbach całkowitych (wzór Bhaskary z VII wieku): dla t od 0 do 1
// sin(pi * t) ~ 16 t (1 - t) / (5 - 4 t (1 - t)). Błąd poniżej 0,2% - dla ucha bez znaczenia.
// 'phase' to numer ramki w okresie o długości 'period'; wynik w zakresie -amplitude..amplitude.
static int sine(int phase, int period, int amplitude) {
    int half = period / 2, sign = 1;
    if (phase >= half) { phase -= half; sign = -1; }
    int q = phase * (half - phase);
    return sign * (amplitude * 16 * q / (5 * half * half - 4 * q));
}

// TON PRÓBNY: wypełniamy wszystkie 32 bufory tym samym tonem i każemy zagrać je raz, od 0 do 31.
// 375 Hz przy 48000 próbek na sekundę to okres równy dokładnie 128 ramek, więc w buforze 1024 ramek
// mieści się równo 8 okresów i kolejne bufory łączą się bez trzasku.
void ac97_test_tone() {
    if (!ac97_ready) { kprintf("[%u] Dźwięk: brak karty AC'97\n", global_ticks); return; }
    int period = (int)(ac97_rate / 375);
    for (int i = 0; i < AC97_BUFFERS; i++) {
        for (int frame = 0; frame < AC97_FRAMES; frame++) {
            short value = (short)sine((i * AC97_FRAMES + frame) % period, period, 8000);
            buffers[i][frame * 2] = value;          // Kanał lewy
            buffers[i][frame * 2 + 1] = value;      // Kanał prawy
        }
        buffer_list[i].flags = (i == AC97_BUFFERS - 1) ? 0x8000 : 0;    // Przerwanie po ostatnim buforze
    }
    // Zatrzymanie i reset kanału (zaczynamy od bufora 0), potem: adres listy, ostatni dozwolony bufor, start
    port_byte_out(bus_port + AC97_PO_CONTROL, 0x02);
    for (int i = 0; i < 100 && (port_byte_in(bus_port + AC97_PO_CONTROL) & 0x02); i++) wait_ms(1);
    port_long_out(bus_port + AC97_PO_BDBAR, buffer_list_physical);
    port_byte_out(bus_port + AC97_PO_LVI, AC97_BUFFERS - 1);
    port_word_out(bus_port + AC97_PO_STATUS, 0x1C);
    port_byte_out(bus_port + AC97_PO_CONTROL, 0x15);        // Graj (bit 0) + przerwania: ostatni bufor (2) i bufor z flagą (4)
    kprintf("[%u] Dźwięk: ton próbny 375 Hz, %u ramek (%u ms)\n", global_ticks, AC97_BUFFERS * AC97_FRAMES,
            AC97_BUFFERS * AC97_FRAMES * 1000 / ac97_rate);
}
