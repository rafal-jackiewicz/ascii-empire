// --- PLIK: include/pcnet.h ---
#ifndef PCNET_H_INCLUDED
#define PCNET_H_INCLUDED

// Koszyk w karuzeli (Deskryptor) - dokładnie 16 bajtów
struct BufferDescriptor {
    unsigned int address;   // Adres RAM, gdzie leży pakiet
    unsigned int status;    // Bity 0-11: rozmiar bufora (ujemny, U2), bity 12-15: jedynki, bit 31: OWN
    unsigned int msg_len;   // Długość ODEBRANEJ wiadomości (wypełnia karta)
    unsigned int reserved;
} __attribute__((packed, aligned(16)));

// Blok Inicjalizacyjny - 28 bajtów danych (sizeof daje 32 przez wyrównanie do 16)
struct InitBlock {
    unsigned short mode;
    unsigned char rlen;
    unsigned char tlen;
    unsigned char mac[6];
    unsigned short reserved;
    unsigned char logical_addr[8];
    unsigned int rx_ring;
    unsigned int tx_ring;
} __attribute__((packed, aligned(16)));

#define RX_BUFFER_SIZE 1536

extern unsigned char my_mac[6];
extern int siec_gotowa;                         // 1 = karta sieciowa działa
extern volatile struct BufferDescriptor tx_desc;
extern volatile struct BufferDescriptor rx_desc;
extern unsigned char rx_buffer[RX_BUFFER_SIZE];

void init_network();                            // Szuka karty na magistrali PCI
int pcnet_start();                              // 1 = karta gotowa
void pcnet_write_csr(unsigned int reg, unsigned int data);
unsigned int pcnet_desc_status(int buffer_size, unsigned int flags);

#endif
