// --- PLIK: src/e1000.c ---
// Sterownik karty sieciowej Intel 8254x ("e1000")

#include "e1000.h"
#include "net.h"
#include "pci.h"
#include "vmm.h"
#include "pmm.h"
#include "sync.h"
#include "irqchip.h"
#include "timer.h"
#include "kprintf.h"
#include "hpet.h"

#define RX_COUNT 32             // Deskryptorów odbiorczych (32 x 16 bajtów - mieszczą się w jednej stronie)
#define TX_COUNT 16             // Deskryptorów nadawczych
#define BUFFER_BYTES 2048       // Karta w ustawieniu domyślnym zakłada bufory po 2048 bajtów

static volatile unsigned int* registers = 0;
static int pci_bus, pci_slot;
static unsigned short device_id;
static unsigned int interrupt_line;

static volatile E1000RxDescriptor* rx_ring;
static volatile E1000TxDescriptor* tx_ring;
static unsigned char* rx_buffers[RX_COUNT];
static unsigned char* tx_buffers[TX_COUNT];
static unsigned int rx_next = 0;        // Deskryptor, w którym spodziewamy się następnej ramki
static unsigned int tx_next = 0;        // Deskryptor, w który wpiszemy następną ramkę
static Spinlock tx_lock = SPINLOCK_INIT;

static unsigned int interrupts = 0, rx_interrupts = 0, link_changes = 0, tx_ring_full = 0, rx_errors = 0;
static NetDevice e1000_device;

static void wait_ms(unsigned int milliseconds) {
    if (hpet_present) hpet_wait_us(milliseconds * 1000);
    else { unsigned int until = global_ticks + milliseconds / 10 + 1; while ((int)(global_ticks - until) < 0) __asm__ volatile("pause"); }
}

static unsigned int reg_read(unsigned int offset) { return registers[offset / 4]; }
static void reg_write(unsigned int offset, unsigned int value) { registers[offset / 4] = value; }

// Znane numery urządzeń o tym samym układzie rejestrów. W QEMU sprawdziliśmy dwa pierwsze (82540EM - karta
// domyślna "-device e1000" - i 82545EM, "-device e1000-82545em"); dwóch pozostałych QEMU nie udaje.
static int find_card() {
    static const unsigned short known[] = { 0x100E, 0x100F, 0x1004, 0x1010 };
    for (int bus = 0; bus < 256; bus++) {
        for (int slot = 0; slot < 32; slot++) {
            unsigned int id = pci_config_read(bus, slot, 0, 0);
            if ((id & 0xFFFF) != 0x8086) continue;
            for (unsigned int i = 0; i < sizeof(known) / sizeof(known[0]); i++) {
                if ((id >> 16) == known[i]) { pci_bus = bus; pci_slot = slot; device_id = (unsigned short)(id >> 16); return 1; }
            }
        }
    }
    return 0;
}

// Słowo z pamięci EEPROM karty: wpisujemy numer słowa i bit "start", czekamy na bit "gotowe".
static int eeprom_read(unsigned int word, unsigned short* value) {
    reg_write(E1000_EERD, (word << 8) | 1);
    for (int i = 0; i < 1000; i++) {
        unsigned int result = reg_read(E1000_EERD);
        if (result & 0x10) { *value = (unsigned short)(result >> 16); return 1; }
        wait_ms(1);
    }
    return 0;
}

// PRZERWANIE. Odczyt rejestru przyczyn jednocześnie je kasuje. Zero w rejestrze znaczy "to nie my"
// (linia przerwań bywa wspólna). Zwracamy 1, gdy obudziliśmy poczmistrza - dyspozytor linii odda mu wtedy procesor.
static int e1000_interrupt(void) {
    if (registers == 0) return 0;
    unsigned int cause = reg_read(E1000_ICR);
    if (cause == 0) return 0;
    interrupts++;
    if (cause & E1000_INT_LSC) link_changes++;
    if (cause & (E1000_INT_RXT0 | E1000_INT_RXDMT0 | E1000_INT_RXO)) {
        rx_interrupts++;
        net_wake();                     // Ramki wybierze wątek poczmistrza...
        return 1;                       // ...i niech dostanie procesor od razu
    }
    return 0;
}

// ODBIÓR (w wątku poczmistrza): idziemy po pierścieniu, dopóki karta zapaliła bit "gotowe".
static void e1000_poll(void) {
    while (rx_ring[rx_next].status & 0x01) {
        volatile E1000RxDescriptor* descriptor = &rx_ring[rx_next];
        // Bit 1 (EOP) mówi, że ramka zmieściła się w tym jednym buforze. Bufory mają 2048 bajtów,
        // a ramka najwyżej 1514 (1518 z sumą kontrolną) - inna sytuacja oznacza błąd, nie normalną pracę.
        if ((descriptor->status & 0x02) && descriptor->errors == 0) net_receive(rx_buffers[rx_next], descriptor->length);
        else rx_errors++;
        descriptor->status = 0;                         // Deskryptor wraca do obiegu...
        reg_write(E1000_RDT, rx_next);                  // ...i mówimy karcie, że wolno jej dojść aż tutaj
        rx_next = (rx_next + 1) % RX_COUNT;
    }
}

// WYSYŁANIE: kopiujemy ramkę do bufora deskryptora i przesuwamy ogon pierścienia.
static int e1000_send(const unsigned char* frame, int length) {
    if (length <= 0 || length > BUFFER_BYTES) return 0;
    spin_lock(&tx_lock);                                // Wysyłać może kilka wątków naraz
    volatile E1000TxDescriptor* descriptor = &tx_ring[tx_next];
    if (!(descriptor->status & 0x01)) {                 // Karta jeszcze nie wysłała tego, co tu leży
        tx_ring_full++;
        spin_unlock(&tx_lock);
        return 0;
    }
    for (int i = 0; i < length; i++) tx_buffers[tx_next][i] = frame[i];
    descriptor->length = (unsigned short)length;
    descriptor->status = 0;
    descriptor->command = 0x01 | 0x02 | 0x08;           // Koniec ramki, dopisz sumę kontrolną, zgłoś wysłanie
    tx_next = (tx_next + 1) % TX_COUNT;
    reg_write(E1000_TDT, tx_next);                      // "Jest co wysyłać - aż do tego miejsca"
    spin_unlock(&tx_lock);
    return 1;
}

static int e1000_link_up(void) { return (reg_read(E1000_STATUS) & 0x02) != 0; }

static void e1000_report(void) {
    unsigned int status = reg_read(E1000_STATUS);
    static const char* speeds[] = { "10", "100", "1000", "1000" };
    kprintf("      e1000 (8086:%04x) na magistrali PCI %d:%d, linia przerwań %u; łącze %s, %s Mb/s, %s\n", device_id, pci_bus, pci_slot,
            interrupt_line, (status & 0x02) ? "jest" : "BRAK", speeds[(status >> 6) & 3], (status & 0x01) ? "pełny dupleks" : "półdupleks");
    kprintf("      przerwań %u (odbiorczych %u, zmian łącza %u); pierścienie: odbiorczy głowa %u ogon %u (my przy %u), nadawczy głowa %u ogon %u\n",
            interrupts, rx_interrupts, link_changes, reg_read(E1000_RDH), reg_read(E1000_RDT), rx_next, reg_read(E1000_TDH), reg_read(E1000_TDT));
    kprintf("      liczniki karty: zgubionych z braku miejsca %u; u nas: błędnych ramek %u, pełny pierścień nadawczy %u razy\n",
            reg_read(E1000_MPC), rx_errors, tx_ring_full);
}

void e1000_init(void) {
    if (!find_card()) {
        kprintf("Poczta: nie ma karty e1000 - gra działa bez sieci\n");
        return;
    }
    // 1. Rejestry. BAR0 wskazuje 128 KB pamięci; bit 0 równy zero znaczy "pamięć, nie porty".
    unsigned int bar0 = pci_config_read(pci_bus, pci_slot, 0, 0x10);
    if (bar0 & 1) { kprintf("Poczta: karta e1000 nie podaje adresu pamięci\n"); return; }
    interrupt_line = pci_config_read(pci_bus, pci_slot, 0, 0x3C) & 0xFF;
    // Zgoda na pamięć (bit 1) i na samodzielny dostęp karty do RAM-u (bit 2)
    pci_config_write(pci_bus, pci_slot, 0, 0x04, pci_config_read(pci_bus, pci_slot, 0, 0x04) | 0x06);
    registers = (volatile unsigned int*)vmm_map_device(bar0 & ~0xFu, 0x20000);
    if (registers == 0) return;

    // 2. Reset. Najpierw wyłączamy wszystkie przerwania, potem bit 26 rejestru sterowania;
    //    karta sama go gasi, gdy skończy. Po resecie przerwania wyłączamy jeszcze raz.
    reg_write(E1000_IMC, 0xFFFFFFFF);
    reg_write(E1000_CTRL, reg_read(E1000_CTRL) | (1u << 26));
    wait_ms(2);
    for (int i = 0; i < 100 && (reg_read(E1000_CTRL) & (1u << 26)); i++) wait_ms(1);
    if (reg_read(E1000_CTRL) & (1u << 26)) { kprintf("Poczta: karta e1000 nie wyszła z resetu\n"); registers = 0; return; }
    reg_write(E1000_IMC, 0xFFFFFFFF);
    (void)reg_read(E1000_ICR);

    // 3. Adres MAC: trzy słowa z pamięci EEPROM. Gdyby odczyt zawiódł, bierzemy to, co karta
    //    sama wczytała do rejestrów adresu przy resecie.
    unsigned short words[3];
    if (eeprom_read(0, &words[0]) && eeprom_read(1, &words[1]) && eeprom_read(2, &words[2])) {
        for (int i = 0; i < 3; i++) { e1000_device.mac[i * 2] = (unsigned char)words[i]; e1000_device.mac[i * 2 + 1] = (unsigned char)(words[i] >> 8); }
    } else {
        unsigned int low = reg_read(E1000_RAL0), high = reg_read(E1000_RAH0);
        for (int i = 0; i < 4; i++) e1000_device.mac[i] = (unsigned char)(low >> (i * 8));
        e1000_device.mac[4] = (unsigned char)high; e1000_device.mac[5] = (unsigned char)(high >> 8);
    }
    unsigned char* mac = e1000_device.mac;
    // Na ten adres karta ma reagować; bit 31 starszej połowy znaczy "wpis ważny"
    reg_write(E1000_RAL0, mac[0] | (mac[1] << 8) | (mac[2] << 16) | ((unsigned int)mac[3] << 24));
    reg_write(E1000_RAH0, mac[4] | (mac[5] << 8) | 0x80000000u);
    for (int i = 0; i < 128; i++) reg_write(E1000_MTA + i * 4, 0);     // Żadnych adresów grupowych

    // 4. Pierścienie. Każdy leży w jednej stronie pamięci; karta dostaje adresy FIZYCZNE.
    unsigned int rx_physical = pmm_alloc_frame_low(), tx_physical = pmm_alloc_frame_low();
    if (rx_physical == 0 || tx_physical == 0) { kprintf("Poczta: brak pamięci na pierścienie\n"); registers = 0; return; }
    rx_ring = (volatile E1000RxDescriptor*)P2V(rx_physical);
    tx_ring = (volatile E1000TxDescriptor*)P2V(tx_physical);
    // Ramka od zarządcy NIE jest wyzerowana - leży w niej to, co zostawił poprzedni właściciel.
    // Karta, zapisując wynik do deskryptora, zmienia tylko swoje pola, a resztę oddaje taką, jaką
    // zastała. Śmieci w polu "błędy" znaczyłyby dla nas: ramka uszkodzona, wyrzucić.
    for (int i = 0; i < PAGE_SIZE; i++) { ((volatile unsigned char*)rx_ring)[i] = 0; ((volatile unsigned char*)tx_ring)[i] = 0; }
    for (int i = 0; i < RX_COUNT + TX_COUNT; i += 2) {                  // Jedna strona = dwa bufory po 2048 bajtów
        unsigned int page = pmm_alloc_frame_low();
        if (page == 0) { kprintf("Poczta: brak pamięci na bufory\n"); registers = 0; return; }
        for (int half = 0; half < 2; half++) {
            int index = i + half;
            unsigned int physical = page + (unsigned int)half * BUFFER_BYTES;
            if (index < RX_COUNT) {
                rx_buffers[index] = (unsigned char*)P2V(physical);
                rx_ring[index].address_low = physical; rx_ring[index].address_high = 0; rx_ring[index].status = 0;
            } else {
                int t = index - RX_COUNT;
                tx_buffers[t] = (unsigned char*)P2V(physical);
                tx_ring[t].address_low = physical; tx_ring[t].address_high = 0;
                tx_ring[t].command = 0; tx_ring[t].status = 0x01;       // "Wysłane": deskryptor wolny
            }
        }
    }
    reg_write(E1000_RDBAL, rx_physical); reg_write(E1000_RDBAH, 0); reg_write(E1000_RDLEN, RX_COUNT * 16);
    reg_write(E1000_RDH, 0); reg_write(E1000_RDT, RX_COUNT - 1);       // Karcie wolno zapełnić wszystkie oprócz jednego
    reg_write(E1000_TDBAL, tx_physical); reg_write(E1000_TDBAH, 0); reg_write(E1000_TDLEN, TX_COUNT * 16);
    reg_write(E1000_TDH, 0); reg_write(E1000_TDT, 0);                  // Głowa = ogon: nie ma nic do wysłania

    // 5. Łącze, odbiornik, nadajnik
    reg_write(E1000_CTRL, reg_read(E1000_CTRL) | (1u << 6) | (1u << 5));       // "Ustaw łącze", prędkość wykryj sama
    reg_write(E1000_TIPG, 10 | (8 << 10) | (6 << 20));                          // Odstępy między ramkami zalecane przez dokumentację
    reg_write(E1000_TCTL, (1u << 1) | (1u << 3) | (0x0Fu << 4) | (0x40u << 12)); // Włącz; dopełniaj krótkie; liczba prób; dystans kolizji
    reg_write(E1000_RCTL, (1u << 1) | (1u << 15) | (1u << 26));                 // Włącz; przyjmuj rozgłoszenia; odetnij sumę kontrolną

    // 6. Przerwania i zgłoszenie się stosowi sieciowemu
    e1000_device.name = "e1000";
    e1000_device.send = e1000_send;
    e1000_device.poll = e1000_poll;
    e1000_device.link_up = e1000_link_up;
    e1000_device.report = e1000_report;
    net_register_device(&e1000_device);
    irq_attach(interrupt_line, e1000_interrupt, "karta sieciowa (e1000)");
    reg_write(E1000_IMS, E1000_INT_RXT0 | E1000_INT_RXDMT0 | E1000_INT_RXO | E1000_INT_LSC);
    kprintf("Poczta: karta e1000 (8086:%04x), adres %02x:%02x:%02x:%02x:%02x:%02x, rejestry pod 0x%08x, linia przerwań %u, kabel %s\n",
            device_id, mac[0], mac[1], mac[2], mac[3], mac[4], mac[5], bar0 & ~0xFu, interrupt_line, e1000_link_up() ? "podłączony" : "odłączony");
}
