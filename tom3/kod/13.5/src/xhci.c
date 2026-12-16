// --- PLIK: src/xhci.c ---
// Port Dalekomorski: kontroler USB w standardzie xHCI. W tym rozdziale tylko go ODNAJDUJEMY:
// szukamy na magistrali PCI, odwzorowujemy rejestry, przejmujemy od BIOS-u, resetujemy
// i czytamy, co jest wetknięte w porty. Rozmowa z urządzeniami zaczyna się w rozdziale 3.2.

#include "kprintf.h"
#include "timer.h"
#include "pci.h"
#include "msi.h"
#include "vmm.h"
#include "hpet.h"
#include "pmm.h"
#include "sync.h"
#include "task.h"
#include "irqchip.h"
#include "irq.h"
#include "monitor.h"
#include "xhci.h"
#include "usb.h"

int xhci_found = 0;
int xhci_running = 0;

static PciDevice* controller = 0;          // Nasz kontroler w Spisie Inwentarza
static int pci_bus, pci_slot, pci_func;
static uptr mmio_physical;
static unsigned int mmio_size;
static unsigned char interrupt_line;
static int interrupt_kind = 0;             // 2 = wiadomości MSI/MSI-X, 1 = linia

static volatile XhciCapRegs* cap;                    // Rejestry możliwości (początek obszaru MMIO)
static XhciOpRegs* op;                      // Rejestry operacyjne (początek + CAPLENGTH)
static XhciPortRegs* ports;                 // Rejestry portów (operacyjne + 0x400)
static unsigned int max_ports, max_slots, max_interrupters;
static int bios_owned_at_start = -1;        // -1 = kontroler nie ma rozszerzenia "USB Legacy Support"
static int bios_handed_over = 0;

// Do którego wydania USB należy port: wpisy z rozszerzenia "Supported Protocol"
static unsigned char port_major[XHCI_MAX_PORTS + 1];    // Indeks = numer portu (od 1); 2 = USB 2, 3 = USB 3
static unsigned char port_minor[XHCI_MAX_PORTS + 1];

// Czekanie w pętli. Mamy zegar HPET, więc mierzymy czas naprawdę; bez niego liczymy tyknięcia.
static void wait_ms(unsigned int milliseconds) {
    if (hpet_present) {
        hpet_wait_us(milliseconds * 1000);
    } else {
        unsigned int until = global_ticks + milliseconds / 10 + 1;
        while ((int)(global_ticks - until) < 0) __asm__ volatile("pause");
    }
}

// JAK DUŻY JEST OBSZAR REJESTRÓW?
// Stara sztuczka magistrali PCI: wpisujemy do rejestru BAR same jedynki i czytamy go z powrotem.
// Bity, których urządzenie nie pozwoliło ustawić, wyznaczają rozmiar. Na czas pomiaru wyłączamy
// urządzeniu dostęp do pamięci - przez chwilę jego "adres" jest bez sensu.
static unsigned int measure_bar0() {
    unsigned int command = pci_config_read(pci_bus, pci_slot, pci_func, 0x04);
    pci_config_write(pci_bus, pci_slot, pci_func, 0x04, command & ~0x03u);

    unsigned int original = pci_config_read(pci_bus, pci_slot, pci_func, 0x10);
    pci_config_write(pci_bus, pci_slot, pci_func, 0x10, 0xFFFFFFFF);
    unsigned int mask = pci_config_read(pci_bus, pci_slot, pci_func, 0x10) & 0xFFFFFFF0;
    pci_config_write(pci_bus, pci_slot, pci_func, 0x10, original);

    pci_config_write(pci_bus, pci_slot, pci_func, 0x04, command);
    return ~mask + 1;                       // Na przykład maska 0xFFFFC000 -> rozmiar 0x4000 (16 KB)
}

// ROZSZERZENIA
// Lista dodatkowych bloków rejestrów. Każdy zaczyna się słowem: numer rozszerzenia (bity 0-7)
// i odległość do następnego (bity 8-15, liczona w słowach 32-bitowych; 0 = koniec listy).
static void walk_extensions() {
    unsigned int offset = (cap->hccparams1 >> 16) * 4;
    while (offset != 0 && offset + 4 <= mmio_size) {
        volatile unsigned int* ext = (volatile unsigned int*)((uptr)cap + offset);
        unsigned int header = ext[0];
        unsigned int id = header & 0xFF;

        if (id == 1) {
            // "USB Legacy Support": BIOS obsługuje klawiaturę USB, udając przed systemem starą
            // klawiaturę PS/2. Dopóki on trzyma kontroler, nie wolno nam go ruszać. Prosimy
            // o przekazanie: ustawiamy bit 24 ("system chce") i czekamy, aż zgaśnie bit 16 ("BIOS ma").
            bios_owned_at_start = (header >> 16) & 1;
            ext[0] = header | (1u << 24);
            for (int i = 0; i < 1000 && (ext[0] & (1u << 16)); i++) wait_ms(1);
            bios_handed_over = !(ext[0] & (1u << 16));
            // Drugie słowo steruje przerwaniami SMI, którymi BIOS podglądał kontroler - gasimy je
            // (bity 29-31 to zgłoszenia, kasowane wpisaniem jedynki).
            ext[1] = (ext[1] & 0x000E1FEEu) | 0xE0000000u;
        }

        if (id == 2) {
            // "Supported Protocol": które porty należą do USB 2, a które do USB 3.
            // Jedno fizyczne gniazdo USB 3 to dla kontrolera DWA porty - po jednym na każdą wersję.
            unsigned int major = header >> 24, minor = (header >> 16) & 0xFF;
            unsigned int first = ext[2] & 0xFF, count = (ext[2] >> 8) & 0xFF;
            for (unsigned int port = first; port < first + count && port <= XHCI_MAX_PORTS; port++) {
                port_major[port] = (unsigned char)major;
                port_minor[port] = (unsigned char)minor;
            }
        }

        unsigned int next = (header >> 8) & 0xFF;
        if (next == 0) break;
        offset += next * 4;
    }
}

// ZATRZYMANIE I RESET
// Nie wiemy, w jakim stanie zostawił kontroler BIOS. Zaczynamy więc od czystej karty:
// 1. gasimy bit "pracuj" i czekamy, aż kontroler potwierdzi zatrzymanie,
// 2. ustawiamy bit "reset" i czekamy, aż sam zgaśnie,
// 3. czekamy, aż zgaśnie "jeszcze niegotowy".
static int halt_and_reset() {
    op->usbcmd &= ~XHCI_CMD_RUN;
    for (int i = 0; i < 100 && !(op->usbsts & XHCI_STS_HALTED); i++) wait_ms(1);
    if (!(op->usbsts & XHCI_STS_HALTED)) return 0;

    op->usbcmd |= XHCI_CMD_RESET;
    for (int i = 0; i < 1000 && (op->usbcmd & XHCI_CMD_RESET); i++) wait_ms(1);
    for (int i = 0; i < 1000 && (op->usbsts & XHCI_STS_NOT_READY); i++) wait_ms(1);
    return !(op->usbcmd & XHCI_CMD_RESET) && !(op->usbsts & XHCI_STS_NOT_READY);
}

// =====================================================================
// PIERŚCIENIE (rozdział 3.2)
// Z kontrolerem xHCI nie rozmawia się rejestrami, tylko KARTKAMI (TRB) układanymi w pamięci.
//   Pierścień poleceń:  my piszemy, kontroler czyta.   "Zrób to."
//   Pierścień zdarzeń:  kontroler pisze, my czytamy.   "Zrobione." / "Coś się stało."
// Skąd czytający wie, które kartki są nowe? Z BITU CYKLU. Piszący oznacza każdą nową kartkę
// bieżącą wartością bitu; czytający czyta, dopóki bit się zgadza. Po każdym okrążeniu
// wartość się odwraca, więc stare kartki z poprzedniego okrążenia "nie pasują" i nikt ich
// nie weźmie za nowe. Nie trzeba żadnych liczników ani blokad między nami a urządzeniem.
// =====================================================================
static XhciInterrupter* interrupter;        // Źródło przerwań nr 0
static volatile unsigned int* doorbells;    // Tablica dzwonków: zapis = "zajrzyj do pierścienia"
static unsigned int slots_enabled;

static unsigned long long* dcbaa;           // Tablica adresów kontekstów urządzeń (użyjemy jej w 3.3)
static unsigned int scratchpad_pages;

static Trb* command_ring;                   // Strona z kartkami poleceń...
static unsigned int command_ring_physical;  // ...i jej adres fizyczny (kontroler zna tylko takie)
static unsigned int command_enqueue;        // Numer kartki, na której napiszemy następne polecenie
static unsigned int command_cycle;          // Bieżąca wartość bitu cyklu po naszej stronie
static unsigned int command_laps;           // Ile razy pierścień poleceń zatoczył koło

static Trb* event_ring;
static unsigned int event_ring_physical;
static unsigned int event_dequeue;          // Numer kartki, którą przeczytamy jako następną
static unsigned int event_cycle;            // Jakiego bitu cyklu spodziewamy się w nowej kartce
static unsigned int event_laps;

static Mutex command_mutex;                 // Jedno polecenie naraz
static volatile int command_done;           // Ustawiane w przerwaniu, gdy przyjdzie potwierdzenie
static volatile unsigned int command_result_code, command_result_slot, command_result_trb;

static unsigned int interrupt_count, events_command, events_port, events_transfer, events_other;
static unsigned int commands_sent;

// Strona pamięci dla kontrolera: wyzerowana ramka. Zwraca adres wirtualny, a przez
// wskaźnik - fizyczny. Ramki leżą w "oknie" jądra, więc zamiana to zwykłe dodawanie.
static void* dma_page(unsigned int* physical) {
    unsigned int frame = pmm_alloc_frame_low();
    if (frame == 0) return 0;
    unsigned int* page = (unsigned int*)P2V(frame);
    for (int i = 0; i < 1024; i++) page[i] = 0;
    *physical = frame;
    return page;
}

// Czeka (kręcąc się w pętli), aż przerwanie ustawi flagę; 0 = minął czas
static int wait_flag(volatile int* flag, unsigned int milliseconds) {
    if (hpet_present) {
        unsigned long long deadline = hpet_now_ns() + (unsigned long long)milliseconds * 1000000;
        while (!*flag && hpet_now_ns() < deadline) __asm__ volatile("pause");
    } else {
        unsigned int until = global_ticks + milliseconds / 10 + 2;
        while (!*flag && (int)(global_ticks - until) < 0) __asm__ volatile("pause");
    }
    return *flag;
}

// POLECENIE
// Piszemy kartkę, dzwonimy dzwonkiem nr 0 i czekamy na zdarzenie "wykonałem polecenie".
// Zwraca kod wyniku (1 = sukces) albo 0, gdy kontroler nie odpowiedział.
static unsigned int xhci_command(unsigned int param_low, unsigned int param_high, unsigned int status,
                                 unsigned int control, unsigned int* slot) {
    mutex_lock(&command_mutex);
    Trb* trb = &command_ring[command_enqueue];
    unsigned int trb_physical = command_ring_physical + command_enqueue * sizeof(Trb);
    trb->param_low = param_low;
    trb->param_high = param_high;
    trb->status = status;
    command_done = 0;
    trb->control = control | command_cycle;     // Bit cyklu na samym końcu: dopiero on "wydaje" kartkę kontrolerowi

    // Ostatnia kartka pierścienia to "Link": odsyła na początek i każe odwrócić bit cyklu
    if (++command_enqueue == RING_TRBS - 1) {
        Trb* link = &command_ring[RING_TRBS - 1];
        link->param_low = command_ring_physical;
        link->param_high = 0;
        link->status = 0;
        link->control = TRB_TYPE(TRB_LINK) | TRB_TOGGLE_CYCLE | command_cycle;
        command_enqueue = 0;
        command_cycle ^= 1;
        command_laps++;
    }
    commands_sent++;
    doorbells[0] = 0;                           // Dzwonek nr 0 należy do kontrolera: "masz nowe polecenie"

    unsigned int code = 0;
    if (wait_flag(&command_done, 1000) && command_result_trb == trb_physical) {
        code = command_result_code;
        if (slot != 0) *slot = command_result_slot;
    }
    mutex_unlock(&command_mutex);
    return code;
}

// ZMIANA W PORCIE: coś wetknięto albo wyjęto. W przerwaniu tylko to odnotowujemy i budzimy
// Kapitana Portu (usb.c) - rozmowa z urządzeniem trwa dziesiątki milisekund, a w przerwaniu
// nie wolno czekać. Gasimy też bity "zmiana", inaczej kontroler nie zgłosiłby następnej.
// Uwaga na zapis do PORTSC! Bit 1 ("port włączony") gaśnie od wpisania JEDYNKI, więc
// odpisanie odczytanej wartości wyłączyłoby port. Odpisujemy tylko zasilanie i bity zmian.
static volatile int port_change[XHCI_MAX_PORTS + 1];

static void port_changed(unsigned int port) {
    if (port == 0 || port > max_ports || port > XHCI_MAX_PORTS) return;
    unsigned int portsc = ports[port - 1].portsc;
    ports[port - 1].portsc = (portsc & PORT_POWER) | (portsc & PORT_CHANGE_BITS);
    if (portsc & PORT_CONNECT_CHANGE) {
        port_change[port] = 1;
        usb_port_event();
    }
}

// =====================================================================
// URZĄDZENIA (rozdział 3.3)
// Każde urządzenie dostaje od kontrolera SLOT, a my dla slotu przygotowujemy:
//   - kontekst wyjściowy: strona, w której KONTROLER zapisuje, co wie o urządzeniu,
//   - kontekst wejściowy: strona, w której MY piszemy, co chcemy zmienić,
//   - pierścień przesyłania dla punktu końcowego nr 0 (sterującego).
// =====================================================================
typedef struct {
    Trb* trbs;
    unsigned int physical;
    unsigned int enqueue;
    unsigned int cycle;
} Ring;

#define MAX_SLOTS 17                        // Sloty numeruje się od 1; włączamy najwyżej 16

typedef struct {
    int used;
    unsigned int* input;                    // Kontekst wejściowy...
    unsigned int input_physical;
    unsigned int* output;                   // ...i wyjściowy
    unsigned int output_physical;
    unsigned char* buffer;                  // Strona na dane przesyłań sterujących
    unsigned int buffer_physical;
    Ring control;                           // Pierścień punktu końcowego nr 0
    // Punkt końcowy przerwaniowy (rozdział 3.4): jeden na urządzenie - tyle potrzebują klawiatura i mysz
    Ring in_ring;
    unsigned int in_index;                  // Numer punktu w kontekście (0 = nie ma)
    unsigned char* in_buffer;               // Tu kontroler wpisuje to, co przysłało urządzenie
    unsigned int in_buffer_physical;
    unsigned int in_length;                 // Ile bajtów zamawiamy za każdym razem
    XhciDataCallback in_callback;
    void* in_context;
    unsigned int in_reports, in_errors;
    // Punkty końcowe masowe (rozdział 13.2): para "do urządzenia" i "do komputera" - tyle ma pamięć USB
    Ring bulk_ring[2];                      // [0] = do urządzenia (OUT), [1] = do komputera (IN)
    unsigned int bulk_index[2];             // Numery punktów w kontekście (0 = nie ma)
    unsigned char* bulk_buffer;             // Strona na dane przesyłań masowych
    unsigned int bulk_buffer_physical;
    volatile int transfer_done[32];         // Indeks: numer punktu końcowego w kontekście (1 = sterujący)
    volatile unsigned int transfer_code[32];
    volatile unsigned int transfer_left[32];    // Ile bajtów NIE zostało przesłanych
} Slot;

static Slot slots[MAX_SLOTS];

static unsigned int context_words() { return (cap->hccparams1 & 4) ? 16 : 8; }     // 64 albo 32 bajty

static void listen_again(unsigned int slot_number);

// Wołane z przerwania: przyszło zdarzenie "skończyłem przesyłanie"
static void transfer_event(unsigned int slot, unsigned int endpoint, unsigned int code, unsigned int left) {
    if (slot == 0 || slot >= MAX_SLOTS || !slots[slot].used) return;
    Slot* s = &slots[slot];
    if (endpoint != 1 && endpoint == s->in_index) {
        // Punkt przerwaniowy: urządzenie coś przysłało. Oddajemy dane właścicielowi i od razu
        // kładziemy na pierścieniu następne zamówienie - inaczej kontroler przestałby pytać.
        if (code == COMPLETION_SUCCESS || code == COMPLETION_SHORT) {
            s->in_reports++;
            s->in_callback(s->in_context, s->in_buffer, s->in_length - left);
            listen_again(slot);
        } else {
            s->in_errors++;                 // Na przykład urządzenie właśnie wyjęto - nie zamawiamy dalej
        }
        return;
    }
    s->transfer_code[endpoint] = code;
    s->transfer_left[endpoint] = left;
    s->transfer_done[endpoint] = 1;
}

// Dopisuje kartkę do pierścienia przesyłania - ta sama mechanika co w pierścieniu poleceń
static void ring_push(Ring* ring, unsigned int param_low, unsigned int param_high, unsigned int status, unsigned int control) {
    Trb* trb = &ring->trbs[ring->enqueue];
    trb->param_low = param_low;
    trb->param_high = param_high;
    trb->status = status;
    trb->control = control | ring->cycle;
    if (++ring->enqueue == RING_TRBS - 1) {
        Trb* link = &ring->trbs[RING_TRBS - 1];
        link->param_low = ring->physical;
        link->param_high = 0;
        link->status = 0;
        link->control = TRB_TYPE(TRB_LINK) | TRB_TOGGLE_CYCLE | ring->cycle;
        ring->enqueue = 0;
        ring->cycle ^= 1;
    }
}


// PRZERWANIE KONTROLERA: czytamy pierścień zdarzeń, dopóki bit cyklu się zgadza
static int xhci_interrupt(void) {
    if (!xhci_running) return 0;
    if (!(op->usbsts & XHCI_STS_EINT) && !(interrupter->iman & 1)) return 0;   // To nie my - linia jest wspólna
    op->usbsts = XHCI_STS_EINT;                 // Gasimy zgłoszenie w kontrolerze (wpisanie jedynki)...
    interrupter->iman = interrupter->iman | 1;  // ...i w źródle przerwań
    interrupt_count++;

    while ((event_ring[event_dequeue].control & TRB_CYCLE) == event_cycle) {
        Trb* event = &event_ring[event_dequeue];
        unsigned int type = TRB_GET_TYPE(event->control);
        if (type == TRB_EV_COMMAND) {
            events_command++;
            command_result_trb = event->param_low;          // Adres kartki z poleceniem, którego dotyczy odpowiedź
            command_result_code = event->status >> 24;
            command_result_slot = event->control >> 24;
            command_done = 1;
        } else if (type == TRB_EV_PORT) {
            events_port++;
            port_changed(event->param_low >> 24);
        } else if (type == TRB_EV_TRANSFER) {
            events_transfer++;
            transfer_event(event->control >> 24, (event->control >> 16) & 0x1F, event->status >> 24, event->status & 0xFFFFFF);
        } else {
            events_other++;
        }
        // Pierścień zdarzeń nie ma kartki "Link": po ostatniej kartce kontroler sam wraca
        // na początek i odwraca bit cyklu. My robimy to samo.
        if (++event_dequeue == RING_TRBS) {
            event_dequeue = 0;
            event_cycle ^= 1;
            event_laps++;
        }
    }
    // Mówimy kontrolerowi, dokąd doczytaliśmy; bit 3 (wpisanie jedynki) gasi znacznik "obsługa trwa"
    interrupter->erdp_low = (event_ring_physical + event_dequeue * sizeof(Trb)) | 8;
    interrupter->erdp_high = 0;
    return 0;
}

// URUCHOMIENIE KONTROLERA
static int xhci_start() {
    unsigned int physical;

    // 1. Ile urządzeń naraz chcemy obsługiwać (każde dostanie "slot")
    slots_enabled = max_slots < 16 ? max_slots : 16;
    op->config = slots_enabled;

    // 2. Tablica adresów kontekstów urządzeń. Pozycja 0 jest szczególna: wskazuje listę stron
    //    "brudnopisu", których kontroler może zażądać na własne notatki (QEMU nie żąda żadnej).
    dcbaa = (unsigned long long*)dma_page(&physical);
    if (dcbaa == 0) return 0;
    op->dcbaap_low = physical;
    op->dcbaap_high = 0;
    scratchpad_pages = (((cap->hcsparams2 >> 21) & 0x1F) << 5) | (cap->hcsparams2 >> 27);
    if (scratchpad_pages > 0) {
        if (scratchpad_pages > 512) return 0;
        unsigned int list_physical;
        unsigned long long* list = (unsigned long long*)dma_page(&list_physical);
        if (list == 0) return 0;
        for (unsigned int i = 0; i < scratchpad_pages; i++) {
            unsigned int page_physical;
            if (dma_page(&page_physical) == 0) return 0;
            list[i] = page_physical;
        }
        dcbaa[0] = list_physical;
    }

    // 3. Pierścień poleceń: podajemy adres pierwszej kartki i początkową wartość bitu cyklu (1)
    command_ring = (Trb*)dma_page(&command_ring_physical);
    if (command_ring == 0) return 0;
    command_enqueue = 0;
    command_cycle = 1;
    op->crcr_low = command_ring_physical | 1;
    op->crcr_high = 0;

    // 4. Pierścień zdarzeń: strona na kartki i jednopozycyjna tabela odcinków (adres + liczba kartek)
    event_ring = (Trb*)dma_page(&event_ring_physical);
    unsigned int table_physical;
    unsigned int* table = (unsigned int*)dma_page(&table_physical);
    if (event_ring == 0 || table == 0) return 0;
    table[0] = event_ring_physical;
    table[1] = 0;
    table[2] = RING_TRBS;
    event_dequeue = 0;
    event_cycle = 1;

    interrupter = (XhciInterrupter*)((uptr)cap + (cap->rtsoff & ~0x1Fu) + 0x20);
    doorbells = (volatile unsigned int*)((uptr)cap + (cap->dboff & ~0x3u));
    interrupter->erstsz = 1;
    interrupter->erdp_low = event_ring_physical;
    interrupter->erdp_high = 0;
    interrupter->erstba_low = table_physical;   // Ten zapis jest ostatni: po nim kontroler zaczyna używać pierścienia
    interrupter->erstba_high = 0;
    interrupter->imod = 0;

    // 5. Przerwania: wiadomości MSI/MSI-X albo - po staremu - linia dzielona z innymi; potem zgoda w źródle i w kontrolerze
    mutex_init(&command_mutex, "polecenia USB");
    xhci_running = 1;
    interrupt_kind = pci_attach_interrupt(controller, xhci_interrupt, "kontroler USB (xHCI)");
    if (interrupt_kind == 0) return 0;
    interrupter->iman = 3;                      // Bit 1: zgłaszaj; bit 0: skasuj ewentualne stare zgłoszenie
    op->usbcmd |= XHCI_CMD_INTE;

    // 6. Start!
    op->usbcmd |= XHCI_CMD_RUN;
    for (int i = 0; i < 100 && (op->usbsts & XHCI_STS_HALTED); i++) wait_ms(1);
    if (op->usbsts & XHCI_STS_HALTED) { xhci_running = 0; return 0; }

    // 7. Próba łączności: polecenie, które nic nie robi - ale musi wrócić potwierdzenie
    unsigned int code = xhci_command(0, 0, 0, TRB_TYPE(TRB_NOOP_COMMAND), 0);
    if (code != COMPLETION_SUCCESS) {
        kprintf("USB: kontroler xHCI nie odpowiedział na polecenie próbne (kod %u, przerwań %u)\n", code, interrupt_count);
        xhci_running = 0;
        return 0;
    }
    return 1;
}

// Zamówienie "daj znać, gdy urządzenie coś przyśle": jedna zwykła kartka wskazująca bufor.
// Kontroler sam odpytuje urządzenie co ustalony odstęp; dopóki ono milczy, kartka czeka.
static void listen_again(unsigned int slot_number) {
    Slot* slot = &slots[slot_number];
    ring_push(&slot->in_ring, slot->in_buffer_physical, 0, slot->in_length, TRB_TYPE(TRB_NORMAL) | TRB_IOC | TRB_ISP);
    doorbells[slot_number] = slot->in_index;            // Dzwonek slotu, wartość = numer punktu końcowego
}

unsigned int xhci_port_count() { return xhci_running ? (max_ports < XHCI_MAX_PORTS ? max_ports : XHCI_MAX_PORTS) : 0; }
int xhci_port_connected(unsigned int port) { return (ports[port - 1].portsc & PORT_CONNECTED) != 0; }
int xhci_port_version(unsigned int port) { return port_major[port]; }
int xhci_port_take_change(unsigned int port) { return atomic_exchange((volatile int*)&port_change[port], 0); }

// RESET PORTU
// Urządzenie USB 2 po wetknięciu milczy: port trzeba zresetować, dopiero wtedy kontroler pozna
// jego prędkość i włączy port. Porty USB 3 robią to same - tam tylko czekamy.
// Wolno wołać tylko z wątku (zasypiamy na czas resetu).
int xhci_port_reset(unsigned int port, unsigned int* speed) {
    XhciPortRegs* regs = &ports[port - 1];
    if (!(regs->portsc & PORT_CONNECTED)) return 0;
    // Gasimy stare bity "zmiana" i własną notatkę o zmianie. Bez tego zdarzenie "reset zakończony"
    // zastałoby wciąż zapalony bit "wetknięto" - i wzięlibyśmy je za wyjęcie i ponowne wetknięcie.
    regs->portsc = (regs->portsc & PORT_POWER) | (regs->portsc & PORT_CHANGE_BITS);
    port_change[port] = 0;
    if (port_major[port] != 3) regs->portsc = (regs->portsc & PORT_POWER) | PORT_RESET;

    for (int i = 0; i < 50; i++) {                      // Do pół sekundy
        unsigned int portsc = regs->portsc;
        if (!(portsc & PORT_RESET) && (portsc & PORT_ENABLED)) {
            sleep(2);                                   // Urządzenie ma prawo do 10 ms oddechu po resecie
            *speed = PORT_SPEED(regs->portsc);
            return 1;
        }
        sleep(1);
    }
    return 0;
}

static void free_slot_memory(Slot* slot) {
    if (slot->input_physical) pmm_free_frame(slot->input_physical);
    if (slot->output_physical) pmm_free_frame(slot->output_physical);
    if (slot->buffer_physical) pmm_free_frame(slot->buffer_physical);
    if (slot->control.physical) pmm_free_frame(slot->control.physical);
    if (slot->in_ring.physical) pmm_free_frame(slot->in_ring.physical);
    if (slot->in_buffer_physical) pmm_free_frame(slot->in_buffer_physical);
    for (int i = 0; i < 2; i++) { if (slot->bulk_ring[i].physical) pmm_free_frame(slot->bulk_ring[i].physical); slot->bulk_ring[i].physical = 0; slot->bulk_index[i] = 0; }
    if (slot->bulk_buffer_physical) pmm_free_frame(slot->bulk_buffer_physical);
    slot->bulk_buffer_physical = 0;
    slot->in_ring.physical = slot->in_buffer_physical = 0;
    slot->input_physical = slot->output_physical = slot->buffer_physical = slot->control.physical = 0;
    slot->used = 0;
}

// SLOT I ADRES
// 1. "Enable Slot": kontroler przydziela numer slotu.
// 2. Wypełniamy kontekst wejściowy: kto to jest (prędkość, port) i jak rozmawiać z jego
//    punktem końcowym nr 0 (rozmiar pakietu, adres pierścienia).
// 3. "Address Device": kontroler SAM wysyła urządzeniu prośbę SET_ADDRESS i zapisuje wynik
//    w kontekście wyjściowym. W starszych standardach robił to system operacyjny.
unsigned int xhci_open_device(unsigned int port, unsigned int speed, unsigned int packet_size) {
    unsigned int slot_number = 0;
    if (xhci_command(0, 0, 0, TRB_TYPE(TRB_ENABLE_SLOT), &slot_number) != COMPLETION_SUCCESS) return 0;
    if (slot_number == 0 || slot_number >= MAX_SLOTS) return 0;

    Slot* slot = &slots[slot_number];
    for (int i = 0; i < 32; i++) slot->transfer_done[i] = 0;
    slot->in_index = 0;
    slot->in_reports = slot->in_errors = 0;
    slot->input = (unsigned int*)dma_page(&slot->input_physical);
    slot->output = (unsigned int*)dma_page(&slot->output_physical);
    slot->buffer = (unsigned char*)dma_page(&slot->buffer_physical);
    slot->control.trbs = (Trb*)dma_page(&slot->control.physical);
    slot->control.enqueue = 0;
    slot->control.cycle = 1;
    if (!slot->input || !slot->output || !slot->buffer || !slot->control.trbs) {
        free_slot_memory(slot);
        xhci_command(0, 0, 0, TRB_TYPE(TRB_DISABLE_SLOT) | (slot_number << 24), 0);
        return 0;
    }
    slot->used = 1;
    dcbaa[slot_number] = slot->output_physical;         // Kontroler musi wiedzieć, gdzie ma pisać

    unsigned int words = context_words();
    unsigned int* control_context = slot->input;        // Część 0: co dodajemy/zmieniamy
    unsigned int* slot_context = slot->input + words;   // Część 1: opis urządzenia
    unsigned int* endpoint0 = slot->input + 2 * words;  // Część 2: punkt końcowy nr 0
    control_context[1] = 0x3;                           // Bity 0 i 1: "dodaję opis urządzenia i punkt nr 0"
    slot_context[0] = (1u << 27) | (speed << 20);       // Bity 27-31: ostatni używany wpis (1); bity 20-23: prędkość
    slot_context[1] = port << 16;                       // Bity 16-23: numer portu w komputerze
    endpoint0[1] = (3u << 1) | (4u << 3) | (packet_size << 16);    // 3 próby przy błędzie; rodzaj 4 = sterujący; rozmiar pakietu
    endpoint0[2] = slot->control.physical | 1;          // Adres pierścienia + początkowy bit cyklu
    endpoint0[3] = 0;
    endpoint0[4] = 8;                                   // Przeciętna długość przesyłki (wskazówka dla kontrolera)

    unsigned int code = xhci_command(slot->input_physical, 0, 0, TRB_TYPE(TRB_ADDRESS_DEVICE) | (slot_number << 24), 0);
    if (code != COMPLETION_SUCCESS) {
        kprintf("[%u] USB: port %u: kontroler nie nadał adresu (kod %u)\n", global_ticks, port, code);
        xhci_close_device(slot_number);
        return 0;
    }
    return slot_number;
}

// Urządzenia o prędkości Full mogą mieć pakiet 8, 16, 32 albo 64 bajty - dowiadujemy się tego
// dopiero z pierwszych ośmiu bajtów deskryptora. Wtedy poprawiamy kontekst tym poleceniem.
int xhci_set_packet_size(unsigned int slot_number, unsigned int packet_size) {
    Slot* slot = &slots[slot_number];
    unsigned int words = context_words();
    slot->input[0] = 0;
    slot->input[1] = 0x2;                               // Zmieniamy tylko punkt końcowy nr 0
    unsigned int* endpoint0 = slot->input + 2 * words;
    endpoint0[1] = (endpoint0[1] & 0xFFFF) | (packet_size << 16);
    return xhci_command(slot->input_physical, 0, 0, TRB_TYPE(TRB_EVALUATE_CTX) | (slot_number << 24), 0) == COMPLETION_SUCCESS;
}

unsigned int xhci_device_address(unsigned int slot_number) {
    return slots[slot_number].output[3] & 0xFF;         // Kontekst wyjściowy, opis urządzenia, słowo 3
}

void xhci_close_device(unsigned int slot_number) {
    if (slot_number == 0 || slot_number >= MAX_SLOTS || !slots[slot_number].used) return;
    unsigned long flags = irq_save();                    // Przerwanie nie może już wołać właściciela punktu przerwaniowego
    slots[slot_number].in_index = 0;
    irq_restore(flags);
    xhci_command(0, 0, 0, TRB_TYPE(TRB_DISABLE_SLOT) | (slot_number << 24), 0);
    dcbaa[slot_number] = 0;
    free_slot_memory(&slots[slot_number]);
}

// PUNKT KOŃCOWY PRZERWANIOWY
// Nazwa myli: urządzenie USB nie potrafi niczego "zgłosić" samo. To kontroler pyta je regularnie
// "masz coś?", a ono odpowiada danymi albo "nie mam". Odstęp między pytaniami podaje deskryptor.
// Żeby kontroler zaczął pytać, trzeba mu opisać punkt końcowy poleceniem "Configure Endpoint".
int xhci_open_interrupt_in(unsigned int slot_number, unsigned int speed, unsigned char endpoint_address,
                           unsigned int max_packet_size, unsigned char interval,
                           XhciDataCallback callback, void* context) {
    if (slot_number == 0 || slot_number >= MAX_SLOTS || !slots[slot_number].used) return 0;
    Slot* slot = &slots[slot_number];
    if (slot->in_index != 0 || !(endpoint_address & 0x80) || max_packet_size == 0 || max_packet_size > 1024) return 0;

    // Numer punktu w kontekście: 2 * numer + 1 dla kierunku "do komputera" (punkt 1 IN to pozycja 3)
    unsigned int index = (endpoint_address & 0x0F) * 2 + 1;

    // Odstęp zapisuje się jako wykładnik: pytaj co 2^n * 125 mikrosekund. Urządzenia High i Super
    // podają w deskryptorze n+1; wolniejsze podają milisekundy, które trzeba przeliczyć.
    unsigned int exponent;
    if (speed >= 3) {
        exponent = interval > 0 ? interval - 1u : 0;
        if (exponent > 15) exponent = 15;
    } else {
        unsigned int microframes = (interval > 0 ? interval : 1u) * 8;      // 1 ms = 8 * 125 us
        exponent = 3;
        while (exponent < 10 && (2u << exponent) <= microframes) exponent++;
    }

    slot->in_ring.trbs = (Trb*)dma_page(&slot->in_ring.physical);
    slot->in_buffer = (unsigned char*)dma_page(&slot->in_buffer_physical);
    if (!slot->in_ring.trbs || !slot->in_buffer) return 0;
    slot->in_ring.enqueue = 0;
    slot->in_ring.cycle = 1;
    slot->in_length = max_packet_size;
    slot->in_callback = callback;
    slot->in_context = context;

    unsigned int words = context_words();
    for (int i = 0; i < 1024; i++) slot->input[i] = 0;
    slot->input[1] = 1u | (1u << index);                // Zmieniamy opis urządzenia (bit 0) i dodajemy nowy punkt
    unsigned int* slot_context = slot->input + words;
    for (int i = 0; i < 3; i++) slot_context[i] = slot->output[i];      // Opis urządzenia przepisujemy z tego, co ma kontroler...
    slot_context[0] = (slot_context[0] & 0x07FFFFFF) | (index << 27);   // ...i poprawiamy "ostatni używany wpis"
    unsigned int* endpoint = slot->input + (index + 1) * words;
    endpoint[0] = exponent << 16;
    endpoint[1] = (3u << 1) | (7u << 3) | (max_packet_size << 16);      // Rodzaj 7 = przerwaniowy, do komputera
    endpoint[2] = slot->in_ring.physical | 1;
    endpoint[3] = 0;
    endpoint[4] = max_packet_size | (max_packet_size << 16);            // Przeciętna i największa porcja danych

    unsigned int code = xhci_command(slot->input_physical, 0, 0, TRB_TYPE(TRB_CONFIGURE_EP) | (slot_number << 24), 0);
    if (code != COMPLETION_SUCCESS) {
        kprintf("[%u] USB: slot %u: kontroler odrzucił punkt końcowy 0x%02x (kod %u)\n", global_ticks, slot_number, endpoint_address, code);
        return 0;
    }
    unsigned long flags = irq_save();
    slot->in_index = index;
    listen_again(slot_number);                          // Pierwsze zamówienie; następne składa już przerwanie
    irq_restore(flags);
    return 1;
}

// PUNKTY KOŃCOWE MASOWE (rozdział 13.2)
// "Masowy" (bulk) to trzeci z czterech rodzajów przesyłania USB: duże porcje danych bez gwarancji
// terminu, za to z gwarancją dostarczenia. Tak rozmawia pamięć USB. Urządzenie ma dwa takie punkty,
// po jednym na kierunek; otwieramy oba jednym poleceniem "Configure Endpoint".
// W odróżnieniu od punktu przerwaniowego nikt tu nie nasłuchuje na zapas: każdą przesyłkę zamawia
// i czeka na nią wątek, który jej potrzebuje.
int xhci_open_bulk(unsigned int slot_number, unsigned char out_address, unsigned int out_packet,
                   unsigned char in_address, unsigned int in_packet) {
    if (slot_number == 0 || slot_number >= MAX_SLOTS || !slots[slot_number].used) return 0;
    Slot* slot = &slots[slot_number];
    if (slot->bulk_index[0] != 0 || (out_address & 0x80) || !(in_address & 0x80)) return 0;
    if (out_packet == 0 || out_packet > 1024 || in_packet == 0 || in_packet > 1024) return 0;

    // Numer punktu w kontekście: 2 * numer dla kierunku "do urządzenia", 2 * numer + 1 dla "do komputera"
    unsigned int index[2] = { (out_address & 0x0Fu) * 2, (in_address & 0x0Fu) * 2 + 1 };
    unsigned int packet[2] = { out_packet, in_packet };
    for (int i = 0; i < 2; i++) {
        slot->bulk_ring[i].trbs = (Trb*)dma_page(&slot->bulk_ring[i].physical);
        if (!slot->bulk_ring[i].trbs) return 0;
        slot->bulk_ring[i].enqueue = 0;
        slot->bulk_ring[i].cycle = 1;
    }
    slot->bulk_buffer = (unsigned char*)dma_page(&slot->bulk_buffer_physical);
    if (!slot->bulk_buffer) return 0;

    unsigned int words = context_words();
    for (int i = 0; i < 1024; i++) slot->input[i] = 0;
    slot->input[1] = 1u | (1u << index[0]) | (1u << index[1]);
    unsigned int* slot_context = slot->input + words;
    for (int i = 0; i < 3; i++) slot_context[i] = slot->output[i];
    unsigned int last = index[0] > index[1] ? index[0] : index[1];
    if ((slot_context[0] >> 27) > last) last = slot_context[0] >> 27;
    slot_context[0] = (slot_context[0] & 0x07FFFFFF) | (last << 27);
    for (int i = 0; i < 2; i++) {
        unsigned int* endpoint = slot->input + (index[i] + 1) * words;
        endpoint[0] = 0;
        endpoint[1] = (3u << 1) | ((i == 0 ? 2u : 6u) << 3) | (packet[i] << 16);    // Rodzaj 2 = masowy do urządzenia, 6 = masowy do komputera
        endpoint[2] = slot->bulk_ring[i].physical | 1;
        endpoint[3] = 0;
        endpoint[4] = packet[i];                                                    // Przeciętna porcja danych
    }
    unsigned int code = xhci_command(slot->input_physical, 0, 0, TRB_TYPE(TRB_CONFIGURE_EP) | (slot_number << 24), 0);
    if (code != COMPLETION_SUCCESS) {
        kprintf("[%u] USB: slot %u: kontroler odrzucił punkty masowe 0x%02x i 0x%02x (kod %u)\n", global_ticks, slot_number, out_address, in_address, code);
        return 0;
    }
    slot->bulk_index[0] = index[0];
    slot->bulk_index[1] = index[1];
    return 1;
}

// Jedna przesyłka masowa: do 4096 bajtów w kierunku wskazanym przez 'to_computer'.
// Zwraca liczbę przesłanych bajtów albo -1 (błąd lub brak odpowiedzi w zadanym czasie).
// Wolno wołać tylko z wątku i tylko z jednego naraz dla danego urządzenia.
int xhci_bulk(unsigned int slot_number, int to_computer, void* data, unsigned int length, unsigned int timeout_ms) {
    if (slot_number == 0 || slot_number >= MAX_SLOTS || !slots[slot_number].used || length == 0 || length > 4096) return -1;
    Slot* slot = &slots[slot_number];
    int which = to_computer ? 1 : 0;
    unsigned int index = slot->bulk_index[which];
    if (index == 0) return -1;
    unsigned char* bytes = (unsigned char*)data;
    if (!to_computer) for (unsigned int i = 0; i < length; i++) slot->bulk_buffer[i] = bytes[i];

    slot->transfer_done[index] = 0;
    ring_push(&slot->bulk_ring[which], slot->bulk_buffer_physical, 0, length, TRB_TYPE(TRB_NORMAL) | TRB_IOC | (to_computer ? TRB_ISP : 0));
    doorbells[slot_number] = index;
    if (!wait_flag(&slot->transfer_done[index], timeout_ms)) return -1;
    unsigned int code = slot->transfer_code[index];
    if (code != COMPLETION_SUCCESS && code != COMPLETION_SHORT) return -1;
    unsigned int done = length - slot->transfer_left[index];
    if (to_computer) for (unsigned int i = 0; i < done; i++) bytes[i] = slot->bulk_buffer[i];
    return (int)done;
}

// Po błędzie (na przykład odmowie STALL) kontroler ZATRZYMUJE punkt końcowy i nie przyjmie
// następnych kartek. Odblokowanie to dwa polecenia: "Reset Endpoint" i wskazanie, od której
// kartki pierścienia ma czytać dalej (nieudaną przesyłkę po prostu przeskakujemy).
static void recover_control_endpoint(unsigned int slot_number) {
    Slot* slot = &slots[slot_number];
    xhci_command(0, 0, 0, TRB_TYPE(TRB_RESET_ENDPOINT) | (slot_number << 24) | (1u << 16), 0);
    unsigned int next = slot->control.physical + slot->control.enqueue * sizeof(Trb);
    xhci_command(next | slot->control.cycle, 0, 0, TRB_TYPE(TRB_SET_DEQUEUE) | (slot_number << 24) | (1u << 16), 0);
}

// PRZESYŁANIE STERUJĄCE
// Każda rozmowa "konfiguracyjna" z urządzeniem USB ma do trzech etapów, a każdy to jedna kartka:
//   Setup:  osiem bajtów prośby (co, o co, ile) - mieszczą się w samej kartce,
//   Data:   dane w jedną albo drugą stronę (opcjonalnie),
//   Status: puste potwierdzenie w kierunku PRZECIWNYM do danych.
// Zdarzenia żądamy tylko po ostatniej kartce; o błędzie kontroler zawiadomi nas i tak.
int xhci_control(unsigned int slot_number, unsigned char request_type, unsigned char request,
                 unsigned short value, unsigned short index, void* data, unsigned short length) {
    if (slot_number == 0 || slot_number >= MAX_SLOTS || !slots[slot_number].used || length > 4096) return -1;
    Slot* slot = &slots[slot_number];
    int data_in = (request_type & 0x80) != 0;
    unsigned char* bytes = (unsigned char*)data;
    if (length > 0 && !data_in) for (unsigned int i = 0; i < length; i++) slot->buffer[i] = bytes[i];

    // Bity 16-17 kartki Setup: 0 = bez etapu danych, 2 = dane do urządzenia, 3 = dane od urządzenia
    unsigned int transfer_type = (length == 0) ? 0 : (data_in ? 3 : 2);
    slot->transfer_done[1] = 0;
    ring_push(&slot->control, request_type | (request << 8) | ((unsigned int)value << 16),
              index | ((unsigned int)length << 16), 8, TRB_TYPE(TRB_SETUP_STAGE) | TRB_IDT | (transfer_type << 16));
    if (length > 0) {
        ring_push(&slot->control, slot->buffer_physical, 0, length, TRB_TYPE(TRB_DATA_STAGE) | (data_in ? TRB_DIR_IN : 0));
    }
    ring_push(&slot->control, 0, 0, 0, TRB_TYPE(TRB_STATUS_STAGE) | TRB_IOC | ((length > 0 && data_in) ? 0 : TRB_DIR_IN));
    doorbells[slot_number] = 1;                         // Dzwonek slotu, wartość 1 = punkt końcowy nr 0

    if (!wait_flag(&slot->transfer_done[1], 1000)) {
        kprintf("[%u] USB: slot %u nie odpowiedział na prośbę 0x%02x w ciągu sekundy\n", global_ticks, slot_number, request);
        return -1;
    }
    if (slot->transfer_code[1] != COMPLETION_SUCCESS) {
        recover_control_endpoint(slot_number);
        return -1;
    }
    if (length > 0 && data_in) for (unsigned int i = 0; i < length; i++) bytes[i] = slot->buffer[i];
    return length;
}

// SONDA (klawisz A): 600 poleceń "nic nie rób". Pierścień ma 255 miejsc, więc zatoczy koło
// dwa razy - sprawdzamy, że kartka "Link" i odwracanie bitu cyklu działają.
static volatile int probe_running = 0;

static void probe_thread(void* arg) {
    (void)arg;
    unsigned int laps_before = command_laps, interrupts_before = interrupt_count;
    unsigned int failed = 0;
    unsigned long long start_ns = hpet_now_ns();
    unsigned int start_tick = global_ticks;
    for (int i = 0; i < 600; i++) {
        if (xhci_command(0, 0, 0, TRB_TYPE(TRB_NOOP_COMMAND), 0) != COMPLETION_SUCCESS) failed++;
    }
    unsigned int total_us = hpet_present ? (unsigned int)((hpet_now_ns() - start_ns) / 1000) : (global_ticks - start_tick) * 10000;
    kprintf("[%u] USB sonda: 600 poleceń w %u ms (średnio %u us), nieudanych: %u, okrążeń pierścienia: %u, przerwań: %u - %s\n",
            global_ticks, total_us / 1000, total_us / 600, failed, command_laps - laps_before,
            interrupt_count - interrupts_before, failed == 0 ? "ZALICZONA" : "BŁĄD!");
    game_message("USB sonda: 600 poleceń, średnio %u us na polecenie, nieudanych: %u", total_us / 600, failed);
    probe_running = 0;
}

void xhci_probe_start() {
    if (!xhci_running) {
        kprintf("[%u] USB sonda: kontroler xHCI nie pracuje\n", global_ticks);
        return;
    }
    if (probe_running) return;
    probe_running = 1;
    task_create("sonda USB", probe_thread, 0);
}

const char* xhci_speed_name(unsigned int speed) {
    switch (speed) {
        case 1: return "Full (12 Mb/s)";
        case 2: return "Low (1,5 Mb/s)";
        case 3: return "High (480 Mb/s)";
        case 4: return "Super (5 Gb/s)";
        default: return "nieznana";
    }
}

void xhci_report() {
    if (!xhci_found) {
        kprintf("[%u] USB: brak kontrolera xHCI (uruchom QEMU z -device qemu-xhci)\n", global_ticks);
        return;
    }
    kprintf("[%u] USB: kontroler xHCI %u.%u%u na magistrali PCI %d:%d.%d, rejestry %p (%u KB), przerwania: %s (linia z notatki: %u)\n",
            global_ticks, XHCI_VERSION(cap) >> 8, (XHCI_VERSION(cap) >> 4) & 0xF, XHCI_VERSION(cap) & 0xF,
            pci_bus, pci_slot, pci_func, (void*)mmio_physical, mmio_size / 1024,
            interrupt_kind == 2 ? "wiadomości MSI" : interrupt_kind == 1 ? "linia" : "jeszcze nie podłączone", interrupt_line);
    kprintf("      portów: %u, slotów na urządzenia: %u, źródeł przerwań: %u, adresy %s, konteksty po %u bajty\n",
            max_ports, max_slots, max_interrupters, (cap->hccparams1 & 1) ? "64-bitowe" : "32-bitowe",
            (cap->hccparams1 & 4) ? 64 : 32);
    kprintf("      rejestry operacyjne +0x%x, czasu pracy +0x%x, dzwonki +0x%x; stan: %s\n",
            XHCI_CAPLENGTH(cap), cap->rtsoff & ~0x1Fu, cap->dboff & ~0x3u,
            (op->usbsts & XHCI_STS_HALTED) ? "zatrzymany" : "pracuje");
    if (bios_owned_at_start < 0) kprintf("      BIOS: kontroler nie ma rozszerzenia \"USB Legacy Support\"\n");
    else kprintf("      BIOS: %s\n", !bios_owned_at_start ? "nie korzystał z kontrolera" :
                 bios_handed_over ? "korzystał z kontrolera i oddał go na naszą prośbę" : "NIE oddał kontrolera!");

    int connected = 0;
    for (unsigned int n = 1; n <= max_ports && n <= XHCI_MAX_PORTS; n++) {
        unsigned int portsc = ports[n - 1].portsc;
        if (!(portsc & PORT_CONNECTED)) continue;
        connected++;
        kprintf("      port %2u (USB %u.%u): urządzenie, prędkość %s, %s, PORTSC=0x%08x\n",
                n, port_major[n], port_minor[n] >> 4, xhci_speed_name(PORT_SPEED(portsc)),
                (portsc & PORT_ENABLED) ? "włączony" : "jeszcze nie włączony", portsc);
    }
    int usb2 = 0, usb3 = 0;
    for (unsigned int n = 1; n <= max_ports && n <= XHCI_MAX_PORTS; n++) {
        if (port_major[n] == 2) usb2++;
        if (port_major[n] == 3) usb3++;
    }
    kprintf("      portów USB 2: %d, USB 3: %d; zajętych: %d\n", usb2, usb3, connected);
    if (xhci_running) {
        kprintf("      pierścień poleceń: wysłano %u, pozycja %u/%u, okrążeń %u, bit cyklu %u\n",
                commands_sent, command_enqueue, RING_TRBS - 1, command_laps, command_cycle);
        kprintf("      pierścień zdarzeń: pozycja %u/%u, okrążeń %u; zdarzenia: polecenia %u, porty %u, dane %u, inne %u; przerwań: %u\n",
                event_dequeue, RING_TRBS, event_laps, events_command, events_port, events_transfer, events_other, interrupt_count);
        kprintf("      slotów włączonych: %u, stron brudnopisu: %u\n", slots_enabled, scratchpad_pages);
    }
}

void xhci_init() {
    controller = pci_find_class(0x0C0330);          // Magistrala szeregowa, USB, język xHCI
    if (controller == 0) {
        kprintf("USB: nie ma kontrolera xHCI\n");
        return;
    }
    pci_claim(controller, "xHCI");
    pci_bus = controller->bus; pci_slot = controller->slot; pci_func = controller->func;

    // Rejestr BAR0: adres fizyczny rejestrów. Bywa 64-bitowy - firmware UEFI chętnie umieszcza
    // rejestry urządzeń powyżej 4 GB (patrz rozdział 12.1); obie połowy składa pci_bar().
    int is_io = 0;
    mmio_physical = pci_bar(controller, 0, &is_io);
    if (is_io) {
        kprintf("USB: kontroler xHCI zgłasza porty zamiast pamięci - nie umiem z nim rozmawiać\n");
        return;
    }
    mmio_size = measure_bar0();
    interrupt_line = controller->irq_line;
    if (mmio_physical == 0 || mmio_size < 0x1000 || mmio_size > 0x100000) {
        kprintf("USB: dziwny obszar rejestrów kontrolera xHCI (adres %p, rozmiar %u) - rezygnuję\n", (void*)mmio_physical, mmio_size);
        return;
    }

    // Dostęp do pamięci (bit 1) i prawo samodzielnego sięgania do RAM-u (bit 2, "Bus Master")
    pci_enable(controller, 0x06);

    cap = (volatile XhciCapRegs*)vmm_map_device(mmio_physical, mmio_size);
    if (cap == 0) {
        kprintf("USB: nie udało się odwzorować rejestrów kontrolera xHCI\n");
        return;
    }
    op = (XhciOpRegs*)((uptr)cap + XHCI_CAPLENGTH(cap));
    ports = (XhciPortRegs*)((uptr)op + 0x400);
    max_slots = cap->hcsparams1 & 0xFF;
    max_interrupters = (cap->hcsparams1 >> 8) & 0x7FF;
    max_ports = cap->hcsparams1 >> 24;

    walk_extensions();                      // Tu także prosimy BIOS o oddanie kontrolera
    if (bios_owned_at_start == 1 && !bios_handed_over) {
        kprintf("USB: BIOS nie oddał kontrolera xHCI - zostawiam go w spokoju\n");
        return;
    }
    if (!halt_and_reset()) {
        kprintf("USB: kontroler xHCI nie przeszedł resetu (USBCMD=0x%08x, USBSTS=0x%08x)\n", op->usbcmd, op->usbsts);
        return;
    }
    xhci_found = 1;
    if (!xhci_start()) kprintf("USB: nie udało się uruchomić kontrolera xHCI\n");
    xhci_report();
}
