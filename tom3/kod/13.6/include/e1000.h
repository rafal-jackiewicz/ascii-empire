// --- PLIK: include/e1000.h ---
// Karta sieciowa Intel 8254x ("e1000"): rejestry i deskryptory
#ifndef E1000_H_INCLUDED
#define E1000_H_INCLUDED

// Rejestry - przesunięcia w obszarze pamięci wskazanym przez BAR0
#define E1000_CTRL      0x0000      // Sterowanie: reset, "ustaw łącze"
#define E1000_STATUS    0x0008      // Stan: czy kabel podłączony, prędkość
#define E1000_EERD      0x0014      // Odczyt pamięci EEPROM (tam fabryka zapisała adres MAC)
#define E1000_ICR       0x00C0      // Przyczyny przerwania (odczyt je kasuje)
#define E1000_IMS       0x00D0      // Włączenie wybranych przyczyn przerwań
#define E1000_IMC       0x00D8      // Wyłączenie wybranych przyczyn przerwań
#define E1000_RCTL      0x0100      // Sterowanie odbiornikiem
#define E1000_TCTL      0x0400      // Sterowanie nadajnikiem
#define E1000_TIPG      0x0410      // Odstęp między ramkami
#define E1000_RDBAL     0x2800      // Pierścień odbiorczy: adres (młodsze 32 bity)
#define E1000_RDBAH     0x2804      //                      adres (starsze 32 bity)
#define E1000_RDLEN     0x2808      //                      długość w bajtach
#define E1000_RDH       0x2810      //                      głowa: tu pisze karta
#define E1000_RDT       0x2818      //                      ogon: dotąd wolno jej pisać
#define E1000_TDBAL     0x3800      // Pierścień nadawczy: to samo
#define E1000_TDBAH     0x3804
#define E1000_TDLEN     0x3808
#define E1000_TDH       0x3810      //                      głowa: stąd karta wysyła
#define E1000_TDT       0x3818      //                      ogon: tu dopisujemy my
#define E1000_MPC       0x4010      // Licznik: ramki zgubione, bo zabrakło miejsca w pierścieniu
#define E1000_GPRC      0x4074      // Licznik: poprawnie odebrane ramki
#define E1000_GPTC      0x4080      // Licznik: wysłane ramki
#define E1000_MTA       0x5200      // Tablica adresów grupowych (128 rejestrów)
#define E1000_RAL0      0x5400      // Adres MAC, na który karta reaguje (4 młodsze bajty)
#define E1000_RAH0      0x5404      //                                   (2 starsze + bit "ważny")

// Przyczyny przerwań (wspólne numery bitów dla ICR, IMS, IMC)
#define E1000_INT_TXDW   0x01       // Ramka wysłana
#define E1000_INT_LSC    0x04       // Zmienił się stan łącza (kabel)
#define E1000_INT_RXDMT0 0x10       // W pierścieniu odbiorczym kończy się miejsce
#define E1000_INT_RXO    0x40       // Pierścień odbiorczy przepełniony - ramki giną
#define E1000_INT_RXT0   0x80       // Odebrano ramkę

// Deskryptor odbiorczy: 16 bajtów. Adres bufora wpisujemy my, resztę wypełnia karta.
typedef struct {
    unsigned int address_low, address_high;     // Adres FIZYCZNY bufora (64 bity)
    unsigned short length;                      // Ile bajtów karta zapisała
    unsigned short checksum;
    unsigned char status;                       // Bit 0 (DD): gotowe; bit 1 (EOP): koniec ramki
    unsigned char errors;
    unsigned short special;
} __attribute__((packed)) E1000RxDescriptor;

// Deskryptor nadawczy: 16 bajtów. Wypełniamy my; karta zapala bit DD w polu stanu.
typedef struct {
    unsigned int address_low, address_high;
    unsigned short length;
    unsigned char checksum_offset;
    unsigned char command;                      // Bit 0 (EOP): koniec ramki; bit 1 (IFCS): dopisz sumę; bit 3 (RS): zgłoś wysłanie
    unsigned char status;                       // Bit 0 (DD): wysłane
    unsigned char checksum_start;
    unsigned short special;
} __attribute__((packed)) E1000TxDescriptor;

void e1000_init(void);

#endif
