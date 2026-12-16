// --- PLIK: src/ac97.c ---
// Orkiestra Dworska. Głośniczek PC z tomu 1 umiał jedno: włączyć albo wyłączyć falę prostokątną
// o zadanej częstotliwości. Karta dźwiękowa odtwarza PRÓBKI: liczby opisujące wychylenie
// membrany głośnika 48 tysięcy razy na sekundę. Z takich liczb da się złożyć każdy dźwięk.
//
// Karta sama pobiera próbki z pamięci (DMA, jak dysk w tomie 2 i kontroler USB w rozdziale 3).
// My przygotowujemy LISTĘ BUFORÓW i mówimy, do którego wolno jej dojść.
// Ten plik to sterownik karty: nie wie, skąd biorą się próbki (tym zajmuje się audio.c).

#include "io.h"
#include "kprintf.h"
#include "timer.h"
#include "pci.h"
#include "pmm.h"
#include "vmm.h"
#include "hpet.h"
#include "irqchip.h"
#include "sync.h"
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

// Strumień (opis niżej, przy ac97_stream_fill)
Semaphore ac97_buffer_done;                 // Podnoszony w przerwaniu "bufor odtworzony"; śpi na nim wątek orkiestry
static unsigned int write_index = 0;        // Numer bufora, który wypełnimy jako następny
static unsigned int underruns = 0;          // Ile razy karta doszła do końca przygotowanych próbek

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
    if (status & 0x04) underruns++;                 // Doszła do ostatniego dozwolonego bufora: nie zdążyliśmy
    if (status & 0x08) {
        buffers_played++;
        sem_up(&ac97_buffer_done);                  // Budzimy wątek orkiestry: zwolniło się miejsce w kole
        return 1;                                   // ...i prosimy, by dostał procesor od razu (jak wątek dysku)
    }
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
    buffer_list_physical = pmm_alloc_frame_low();
    if (buffer_list_physical == 0) { kprintf("Dźwięk: brak pamięci na listę buforów\n"); return; }
    buffer_list = (Ac97BufferEntry*)P2V(buffer_list_physical);
    for (int i = 0; i < AC97_BUFFERS; i++) {
        buffers_physical[i] = pmm_alloc_frame_low();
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
    sem_init(&ac97_buffer_done, 0);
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
    kprintf("      odtwarzanie: %s, karta w buforze nr %u, wolno jej dojść do %u, my piszemy do %u; przerwań %u, buforów %u, niedoborów %u\n",
            (status & 1) ? "stoi" : "GRA", port_byte_in(bus_port + AC97_PO_CIV),
            port_byte_in(bus_port + AC97_PO_LVI), write_index, interrupt_count, buffers_played, underruns);
}

// =====================================================================
// STRUMIEŃ (rozdział 6.2)
// Ton próbny z 6.1 grał raz: 32 bufory od pierwszego do ostatniego i koniec. Muzyka trwa dłużej
// niż 32 bufory, więc listę traktujemy jak KOŁO - znów pierścień, jak w kontrolerze USB:
//   karta idzie po kole i odtwarza bufor za buforem (jej pozycja to rejestr CIV),
//   my idziemy przed nią i dopisujemy nowe próbki (nasza pozycja to write_index),
//   rejestr LVI mówi karcie, do którego bufora wolno jej dojść.
// Jeśli nie zdążymy dopisać, karta dochodzi do LVI i staje: słychać przerwę. To "niedobór" (underrun).
// =====================================================================
#define AHEAD_TARGET 4                      // Tyle buforów trzymamy przygotowanych z wyprzedzeniem (ok. 85 ms)

static int stream_started = 0;

// Dopisuje bufory, dopóki nie mamy AHEAD_TARGET w zapasie. Próbki dostarcza funkcja 'fill':
// dostaje wskaźnik na bufor i liczbę ramek stereo do wypełnienia.
void ac97_stream_fill(void (*fill)(short* frames, int count)) {
    if (!ac97_ready) return;
    if (!stream_started) {
        // Pierwsze uruchomienie: reset kanału (karta zaczyna od bufora 0) i przerwanie po KAŻDYM buforze
        port_byte_out(bus_port + AC97_PO_CONTROL, 0x02);
        for (int i = 0; i < 100 && (port_byte_in(bus_port + AC97_PO_CONTROL) & 0x02); i++) wait_ms(1);
        port_long_out(bus_port + AC97_PO_BDBAR, buffer_list_physical);
        for (int i = 0; i < AC97_BUFFERS; i++) buffer_list[i].flags = 0x8000;
        write_index = 0;
    }
    int filled = 0;
    while (1) {
        unsigned int playing = stream_started ? port_byte_in(bus_port + AC97_PO_CIV) : 0;
        unsigned int ahead = (write_index - playing) & (AC97_BUFFERS - 1);
        if (stream_started ? ahead >= AHEAD_TARGET : filled >= AHEAD_TARGET) break;
        fill(buffers[write_index], AC97_FRAMES);
        write_index = (write_index + 1) & (AC97_BUFFERS - 1);
        filled++;
        // Przesuwamy granicę: karcie wolno teraz dojść do bufora, który właśnie wypełniliśmy.
        // Jeśli stała po niedoborze, ten zapis ją wznawia.
        port_byte_out(bus_port + AC97_PO_LVI, (write_index - 1) & (AC97_BUFFERS - 1));
    }
    if (!stream_started) {
        port_word_out(bus_port + AC97_PO_STATUS, 0x1C);
        port_byte_out(bus_port + AC97_PO_CONTROL, 0x15);    // Graj + przerwania: "ostatni bufor" i "bufor z flagą"
        stream_started = 1;
    }
}
