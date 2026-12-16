// --- PLIK: src/rtl.c ---
// Sterownik kart sieciowych Realtek pracujących na pierścieniach opisów (tryb "C+").
//
// Karty Realtek mają DWA sposoby pracy. Stary (RTL8139 z lat 90.): jeden duży bufor odbiorczy,
// do którego karta wsypuje ramki jedna za drugą, i cztery sztywne rejestry nadawcze. Nowy,
// wprowadzony w układzie RTL8139C+ i używany przez wszystkie karty gigabitowe (RTL8169, RTL8168):
// dwa pierścienie 16-bajtowych opisów - pomysł ten sam co w karcie e1000 z rozdziału 7.
// Piszemy wyłącznie nowy sposób, bo to on jest w laptopie.
//
// Czym pierścień Realteka różni się od pierścienia e1000:
//   - nie ma rejestrów "głowa" i "ogon". O tym, czyj jest opis, mówi bit 31 w SAMYM OPISIE (OWN);
//   - koniec pierścienia też jest zapisany w opisie (bit 30, EOR), a nie w rejestrze długości;
//   - po wpisaniu ramki trzeba kartę szturchnąć: bit 6 rejestru TPPOLL.

#include "rtl.h"
#include "net.h"
#include "pci.h"
#include "msi.h"
#include "vmm.h"
#include "pmm.h"
#include "sync.h"
#include "timer.h"
#include "kprintf.h"
#include "hpet.h"

#define RX_COUNT 32             // Opisów odbiorczych (32 x 16 = 512 bajtów; pierścień leży w pierwszej połowie strony)
#define TX_COUNT 16             // Opisów nadawczych
#define BUFFER_BYTES 2048       // Bufor na jedną ramkę; pół strony pamięci
#define FRAME_MIN 60            // Najkrótsza ramka Ethernet bez sumy kontrolnej

static volatile unsigned char* registers = 0;
static PciDevice* card = 0;
static unsigned char revision;

static volatile RtlDescriptor* rx_ring;
static volatile RtlDescriptor* tx_ring;
static unsigned char* rx_buffers[RX_COUNT];
static unsigned char* tx_buffers[TX_COUNT];
static unsigned int rx_next = 0;        // Opis, w którym spodziewamy się następnej ramki
static unsigned int tx_next = 0;        // Opis, w który wpiszemy następną ramkę
static Spinlock tx_lock = SPINLOCK_INIT;

static unsigned int interrupts = 0, rx_interrupts = 0, link_changes = 0, ring_empty = 0, tx_ring_full = 0, rx_errors = 0, frames_received = 0, frames_sent = 0;
static NetDevice rtl_device;

// Rejestry mają różne szerokości i trzeba je czytać i pisać DOKŁADNIE taką szerokością, jaką mają.
static unsigned char  r8(unsigned int o)  { return *(volatile unsigned char*)(registers + o); }
static unsigned short r16(unsigned int o) { return *(volatile unsigned short*)(registers + o); }
static unsigned int   r32(unsigned int o) { return *(volatile unsigned int*)(registers + o); }
static void w8(unsigned int o, unsigned char v)   { *(volatile unsigned char*)(registers + o) = v; }
static void w16(unsigned int o, unsigned short v) { *(volatile unsigned short*)(registers + o) = v; }
static void w32(unsigned int o, unsigned int v)   { *(volatile unsigned int*)(registers + o) = v; }

static void wait_ms(unsigned int milliseconds) {
    if (hpet_present) hpet_wait_us(milliseconds * 1000);
    else { unsigned int until = global_ticks + milliseconds / 10 + 1; while ((int)(global_ticks - until) < 0) __asm__ volatile("pause"); }
}

// PRZERWANIE. Przyczyny kasuje się wpisaniem jedynek w te same bity (nie samym odczytem, jak w e1000).
static int rtl_interrupt(void) {
    if (registers == 0) return 0;
    unsigned short cause = r16(RTL_ISR);
    if (cause == 0 || cause == 0xFFFF) return 0;        // 0 = to nie my; same jedynki = karty nie ma (wyjęta, uśpiona)
    w16(RTL_ISR, cause);
    interrupts++;
    if (cause & RTL_INT_LINK) link_changes++;
    if (cause & RTL_INT_RDU) ring_empty++;
    if (cause & (RTL_INT_ROK | RTL_INT_RER | RTL_INT_RDU)) {
        rx_interrupts++;
        net_wake();                     // Ramki wybierze wątek poczmistrza
        return 1;
    }
    return 0;
}

// Oddaje opis odbiorczy karcie: rozmiar bufora, bit "twój", a w ostatnim opisie także "koniec pierścienia".
static void rx_give(unsigned int index) {
    rx_ring[index].vlan = 0;
    rx_ring[index].flags = RTL_OWN | (index == RX_COUNT - 1 ? RTL_EOR : 0) | BUFFER_BYTES;
}

// ODBIÓR (w wątku poczmistrza): idziemy po pierścieniu, dopóki opisy są NASZE (karta zgasiła bit OWN).
static void rtl_poll(void) {
    while (!(rx_ring[rx_next].flags & RTL_OWN)) {
        unsigned int flags = rx_ring[rx_next].flags;
        int length = (int)(flags & 0x1FFF) - 4;         // Karta wlicza 4 bajty sumy kontrolnej - my ich nie chcemy
        // Ramka musi się zaczynać i kończyć w tym jednym buforze (bufor ma 2048 bajtów, ramka najwyżej 1518)
        if ((flags & (RTL_FS | RTL_LS)) == (RTL_FS | RTL_LS) && !(flags & RTL_RX_RES) && length >= 14 && length <= BUFFER_BYTES) {
            frames_received++;
            net_receive(rx_buffers[rx_next], length);
        } else rx_errors++;
        rx_give(rx_next);                               // Opis wraca do karty
        rx_next = (rx_next + 1) % RX_COUNT;
    }
}

// WYSYŁANIE: ramka do bufora, opis dla karty, szturchnięcie.
static int rtl_send(const unsigned char* frame, int length) {
    if (length <= 0 || length > BUFFER_BYTES) return 0;
    spin_lock(&tx_lock);
    volatile RtlDescriptor* descriptor = &tx_ring[tx_next];
    if (descriptor->flags & RTL_OWN) {                  // Karta jeszcze nie wysłała tego, co tu leży
        tx_ring_full++;
        spin_unlock(&tx_lock);
        return 0;
    }
    for (int i = 0; i < length; i++) tx_buffers[tx_next][i] = frame[i];
    // Ramka krótsza niż 60 bajtów jest w Ethernecie niedozwolona. Karta e1000 dopełniała takie sama
    // (bit w rejestrze); tu dopełniamy zerami własnoręcznie - nie każda karta z tej rodziny robi to dobrze.
    for (; length < FRAME_MIN; length++) tx_buffers[tx_next][length] = 0;
    descriptor->vlan = 0;
    descriptor->flags = RTL_OWN | RTL_FS | RTL_LS | (tx_next == TX_COUNT - 1 ? RTL_EOR : 0) | (unsigned int)length;
    tx_next = (tx_next + 1) % TX_COUNT;
    frames_sent++;
    w8(RTL_TPPOLL, 0x40);                               // "Zajrzyj do pierścienia nadawczego"
    spin_unlock(&tx_lock);
    return 1;
}

static int rtl_link_up(void) { return (r8(RTL_MSR) & 0x04) == 0; }

static void rtl_report(void) {
    kprintf("      Realtek (10ec:%04x, wersja 0x%02x) na magistrali PCI %d:%d.%d, linia przerwań %u; łącze %s\n", card->device, revision,
            card->bus, card->slot, card->func, card->irq_line, rtl_link_up() ? "jest" : "BRAK");
    kprintf("      przerwań %u (odbiorczych %u, zmian łącza %u, brak wolnych opisów %u razy); odebrano %u ramek, wysłano %u\n",
            interrupts, rx_interrupts, link_changes, ring_empty, frames_received, frames_sent);
    kprintf("      pierścienie: odbiorczy - my przy opisie %u z %u; nadawczy - następny wolny %u z %u; błędnych ramek %u, pełny pierścień nadawczy %u razy\n",
            rx_next, RX_COUNT, tx_next, TX_COUNT, rx_errors, tx_ring_full);
    kprintf("      rejestry: ustawienia odbiornika 0x%08x, nadajnika 0x%08x, rozkazy 0x%02x, tryb pierścieni 0x%04x\n", r32(RTL_RCR), r32(RTL_TCR), r8(RTL_CHIPCMD), r16(RTL_CPCR));
}

void rtl_init(void) {
    static const unsigned short known_cards[] = { 0x8139 };
    card = pci_find_id(0x10EC, known_cards, sizeof(known_cards) / sizeof(known_cards[0]));
    if (card == 0) return;                              // Cicho: brak tej karty to zwykła sytuacja
    // Numer 10ec:8139 noszą dwa pokolenia układów. Stare (wersja poniżej 0x20) znają tylko pracę
    // z jednym buforem; pierścienie opisów ma dopiero RTL8139C+ (wersja 0x20).
    revision = (unsigned char)(pci_config_read(card->bus, card->slot, card->func, 0x08) & 0xFF);
    if (revision < 0x20) {
        kprintf("Poczta: karta Realtek 10ec:8139 w wersji 0x%02x nie zna pierścieni opisów - pomijam\n", revision);
        return;
    }
    pci_claim(card, "Realtek C+");

    // 1. Rejestry. BAR0 to porty, BAR1 - te same rejestry widziane jako pamięć. Bierzemy pamięć.
    int is_io = 0;
    u64 bar = pci_bar(card, 1, &is_io);
    if (is_io || bar == 0) { kprintf("Poczta: karta Realtek nie podaje adresu pamięci\n"); return; }
    pci_enable(card, 0x06);
    registers = (volatile unsigned char*)vmm_map_device(bar, 0x1000);
    if (registers == 0) return;

    // 2. Reset: bit 4 rejestru rozkazów; karta gasi go sama.
    w8(RTL_CHIPCMD, 0x10);
    for (int i = 0; i < 100 && (r8(RTL_CHIPCMD) & 0x10); i++) wait_ms(1);
    if (r8(RTL_CHIPCMD) & 0x10) { kprintf("Poczta: karta Realtek nie wyszła z resetu\n"); registers = 0; return; }
    w16(RTL_IMR, 0);                                    // Żadnych przerwań, dopóki nie skończymy
    w16(RTL_ISR, 0xFFFF);

    // 3. Adres MAC: sześć rejestrów jednobajtowych, wypełnionych przez kartę z jej pamięci stałej
    unsigned char* mac = rtl_device.mac;
    for (int i = 0; i < 6; i++) mac[i] = r8(RTL_IDR0 + (unsigned int)i);

    // 4. Pierścienie i bufory. Oba pierścienie w jednej stronie: odbiorczy na początku, nadawczy od połowy.
    unsigned int ring_physical = pmm_alloc_frame_low();
    if (ring_physical == 0) { kprintf("Poczta: brak pamięci na pierścienie\n"); registers = 0; return; }
    for (int i = 0; i < PAGE_SIZE; i++) ((volatile unsigned char*)P2V(ring_physical))[i] = 0;
    rx_ring = (volatile RtlDescriptor*)P2V(ring_physical);
    tx_ring = (volatile RtlDescriptor*)P2V(ring_physical + 2048);
    for (int i = 0; i < RX_COUNT + TX_COUNT; i += 2) {                  // Jedna strona = dwa bufory po 2048 bajtów
        unsigned int page = pmm_alloc_frame_low();
        if (page == 0) { kprintf("Poczta: brak pamięci na bufory\n"); registers = 0; return; }
        for (int half = 0; half < 2; half++) {
            int index = i + half;
            unsigned int physical = page + (unsigned int)half * BUFFER_BYTES;
            if (index < RX_COUNT) {
                rx_buffers[index] = (unsigned char*)P2V(physical);
                rx_ring[index].address_low = physical; rx_ring[index].address_high = 0;
                rx_give((unsigned int)index);                           // Wszystkie opisy odbiorcze od razu należą do karty
            } else {
                int t = index - RX_COUNT;
                tx_buffers[t] = (unsigned char*)P2V(physical);
                tx_ring[t].address_low = physical; tx_ring[t].address_high = 0;
                tx_ring[t].flags = (t == TX_COUNT - 1) ? RTL_EOR : 0;   // Nadawcze są nasze: nie ma jeszcze czego wysyłać
            }
        }
    }

    // 5. Ustawienia. Kolejność ma znaczenie: tryb pierścieni, adresy pierścieni, potem dopiero włączenie.
    w8(RTL_CFG9346, 0xC0);                              // Odblokuj rejestry konfiguracji
    w16(RTL_CPCR, 0x0003);                              // Nadawanie i odbiór przez pierścienie opisów
    w32(RTL_TNPDS, ring_physical + 2048); w32(RTL_TNPDS + 4, 0);
    w32(RTL_RDSAR, ring_physical);        w32(RTL_RDSAR + 4, 0);
    w8(RTL_CHIPCMD, 0x0C);                              // Włącz odbiornik i nadajnik
    w32(RTL_RCR, 0x0000E70A);                           // Ramki do nas (bit 1), rozgłoszenia (bit 3); bez progu kolejki (bity 13-15); paczka przesyłu: bity 8-10
    w32(RTL_TCR, 0x03000700);                           // Zwykły odstęp między ramkami, największa paczka przesyłu
    w8(RTL_CFG9346, 0x00);                              // Zablokuj z powrotem

    // 6. Przerwania i zgłoszenie się stosowi sieciowemu
    rtl_device.name = "Realtek C+";
    rtl_device.send = rtl_send;
    rtl_device.poll = rtl_poll;
    rtl_device.link_up = rtl_link_up;
    rtl_device.report = rtl_report;
    net_register_device(&rtl_device);
    pci_attach_interrupt(card, rtl_interrupt, "karta sieciowa (Realtek)");
    w16(RTL_IMR, RTL_INT_ROK | RTL_INT_RER | RTL_INT_RDU | RTL_INT_LINK);
    kprintf("Poczta: karta Realtek C+ (10ec:%04x, wersja 0x%02x), adres %02x:%02x:%02x:%02x:%02x:%02x, rejestry pod 0x%08x, linia przerwań %u, kabel %s\n",
            card->device, revision, mac[0], mac[1], mac[2], mac[3], mac[4], mac[5], (unsigned int)bar, card->irq_line, rtl_link_up() ? "podłączony" : "odłączony");
    kprintf("      pierścienie opisów: odbiorczy %u x 16 bajtów, nadawczy %u x 16 bajtów, bufory po %u bajtów\n", RX_COUNT, TX_COUNT, BUFFER_BYTES);
}
