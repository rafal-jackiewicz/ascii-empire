// --- PLIK: src/pcnet.c ---
// Sterownik karty sieciowej AMD PCnet

#include "io.h"
#include "pci.h"
#include "timer.h"
#include "pcnet.h"
#include "vmm.h"

// SKANER POCZTY I NASZE ZMIENNE SIECIOWE
unsigned int pcnet_io_base = 0;          // Tu zapiszemy adres bazy portów naszej karty
unsigned char my_mac[6];                 // 6-bajtowa tablica na naszą pieczęć nadawcy
int siec_gotowa = 0;                     // Flaga: 1 jeśli mamy kartę!
int pcnet_bus = 0;                       // Numer korytarza (szyny), na którym urzęduje karta
int pcnet_slot = 0;                      // Numer pokoju (slotu) karty - przyda się w rozdziale 9.2

void init_network() {
    // Szukamy po wszystkich pokojach w urzędzie (szyny 0-255, urządzenia 0-31)
    for (int bus = 0; bus < 256; bus++) {
        for (int slot = 0; slot < 32; slot++) {
            // Offset 0 kryje w sobie Vendor ID i Device ID ulepione w jedną liczbę
            unsigned int vendor_device = pci_config_read(bus, slot, 0, 0);
            
            // 0xFFFFFFFF oznacza "Pusty pokój" (brak urządzenia)
            if (vendor_device != 0xFFFFFFFF) { 
                
                // Szukamy AMD PCnet-FAST III (Vendor: 0x1022, Device: 0x2000)
                // W little-endian i 32-bitowej liczbie scala się to jako 0x20001022
                if (vendor_device == 0x20001022) {
                    
                    // HURRA! ZNALEŹLIŚMY KARTĘ! 
                    // Odczytujemy rejestr BAR0 (offset 0x10), by poznać jej porty I/O
                    unsigned int bar0 = pci_config_read(bus, slot, 0, 0x10);
                    
                    // Odrzucamy dwa najniższe bity konfiguracyjne (zostawiamy czysty adres portu)
                    pcnet_io_base = bar0 & 0xFFFFFFFC;
                    
                    // Karta AMD PCnet jest na tyle miła, że udostępnia swój fizyczny adres MAC 
                    // bezpośrednio na 6 pierwszych portach, zaczynając od pcnet_io_base!
                    for(int i = 0; i < 6; i++) {
                        my_mac[i] = port_byte_in(pcnet_io_base + i);
                    }
                    
                    pcnet_bus = bus;   // Zapamiętujemy adres pokoju na później
                    pcnet_slot = slot;
                    siec_gotowa = 1; // Flaga w górę, dyplomacja odblokowana!
                    return;          // Koniec poszukiwań
                }
            }
        }
    }
}

// REZERWACJA PAMIĘCI (Zmienne globalne dla Poczty)
#define RX_BUFFER_SIZE 1536       // Największa ramka Ethernet ma 1518 bajtów (z 4-bajtową sumą kontrolną) - bierzemy z zapasem

struct InitBlock pcnet_init_block;
volatile struct BufferDescriptor tx_desc; // Tylko jeden koszyk wysyłkowy dla prostoty
volatile struct BufferDescriptor rx_desc; // Tylko jeden koszyk odbiorczy
// Bufor odbiorczy MUSI pomieścić największą możliwą ramkę - karta wpisze do niego
// wszystko, co usłyszy na kablu, a nie tylko nasze małe paczki ze złotem!
unsigned char rx_buffer[RX_BUFFER_SIZE] __attribute__((aligned(16)));


// Złote funkcje do rozmowy z rejestrami karty.
// Karta ma dwa okienka: RAP (wybór numeru rejestru) oraz okienko z danymi:
// RDP (io+0x10) dla rejestrów sterujących CSR oraz BDP (io+0x1C) dla rejestrów magistrali BCR.
void pcnet_write_csr(unsigned int reg, unsigned int data) {
    port_dword_out(pcnet_io_base + 0x14, reg);  // RAP (Register Address Port)
    port_dword_out(pcnet_io_base + 0x10, data); // RDP (Register Data Port)
}

unsigned int pcnet_read_csr(unsigned int reg) {
    port_dword_out(pcnet_io_base + 0x14, reg);
    return port_dword_in(pcnet_io_base + 0x10);
}

void pcnet_write_bcr(unsigned int reg, unsigned int data) {
    port_dword_out(pcnet_io_base + 0x14, reg);  // RAP
    port_dword_out(pcnet_io_base + 0x1C, data); // BDP (Bus Data Port)
}

// Wartość pola 'status' oddająca koszyk karcie: OWN + rozmiar bufora zapisany "po sprzętowemu"
unsigned int pcnet_desc_status(int buffer_size, unsigned int flags) {
    return 0x80000000 | flags | 0xF000 | ((unsigned int)(-buffer_size) & 0x0FFF);
}

// START URZĘDU POCZTOWEGO
// Zwraca 1, gdy karta zgłosiła gotowość, 0 w razie porażki.
int pcnet_start() {
    // A. Pozwalamy karcie na samodzielne sięganie do RAM-u (DMA / "Bus Mastering").
    // W rejestrze Command (offset 0x04 konfiguracji PCI) ustawiamy bit 0 (porty I/O) i bit 2 (Bus Master).
    unsigned int command = pci_config_read(pcnet_bus, pcnet_slot, 0, 0x04);
    pci_config_write(pcnet_bus, pcnet_slot, 0, 0x04, command | 0x05);

    // B. Reset karty: wystarczy ODCZYTAĆ rejestr resetu (w obu trybach pracy, 32- i 16-bitowym)
    port_dword_in(pcnet_io_base + 0x18);
    port_word_in(pcnet_io_base + 0x14);
    sleep(2); // Dajemy układowi chwilę na otrząśnięcie się (20 ms)

    // C. Po resecie karta rozmawia 16-bitowo. Jeden 32-bitowy zapis do okienka RDP
    // przełącza ją na stałe w tryb 32-bitowy (DWIO) - od teraz działają nasze funkcje pcnet_write_*.
    port_dword_out(pcnet_io_base + 0x10, 0);

    // D. Rejestr BCR20 = 2: "Będę ci podawał struktury w nowoczesnym, 32-bitowym formacie"
    pcnet_write_bcr(20, 2);

    // E. Przygotowujemy koszyk odbiorczy (Rx) - od razu oddajemy go karcie (bit OWN)
    // UWAGA: karta sieciowa sięga do pamięci SAMA (DMA), z pominięciem procesora i jego
    // tablic stron. Rozumie wyłącznie adresy FIZYCZNE - każdy adres dla niej zamieniamy przez V2P().
    rx_desc.address = V2P(rx_buffer);
    rx_desc.msg_len = 0;
    rx_desc.status = pcnet_desc_status(RX_BUFFER_SIZE, 0);

    // F. Przygotowujemy koszyk nadawczy (Tx)
    tx_desc.address = 0;     // Adres paczki wpiszemy tuż przed wysyłką
    tx_desc.msg_len = 0;
    tx_desc.status = 0; // Pusty, należy do nas

    // G. Wypełniamy Blok Inicjalizacyjny
    pcnet_init_block.mode = 0;
    pcnet_init_block.rlen = 0; // 0 oznacza długość karuzeli = 1 koszyk
    pcnet_init_block.tlen = 0;
    for (int i = 0; i < 6; i++) pcnet_init_block.mac[i] = my_mac[i];
    pcnet_init_block.reserved = 0;
    for (int i = 0; i < 8; i++) pcnet_init_block.logical_addr[i] = 0;
    pcnet_init_block.rx_ring = V2P(&rx_desc);
    pcnet_init_block.tx_ring = V2P(&tx_desc);

    // H. Podajemy karcie adres Bloku (w dwóch połówkach: rejestry CSR1 i CSR2)
    unsigned int init_addr = V2P(&pcnet_init_block);
    pcnet_write_csr(1, init_addr & 0xFFFF);         // Młodsza połowa adresu
    pcnet_write_csr(2, (init_addr >> 16) & 0xFFFF); // Starsza połowa adresu

    // I. Komenda INIT (bit 0 rejestru CSR0): "Przeczytaj Blok Inicjalizacyjny"
    pcnet_write_csr(0, 0x0001);

    // Czekamy, aż karta zapali bit IDON (0x0100 = "Initialization Done")
    int gotowa = 0;
    for (int i = 0; i < 100000; i++) {
        if (pcnet_read_csr(0) & 0x0100) { gotowa = 1; break; }
    }
    if (!gotowa) return 0;

    // J. Komenda START (bit 1). Zapis jedynki w miejscu IDON gasi tę lampkę kontrolną.
    pcnet_write_csr(0, 0x0102);
    return 1;
}
