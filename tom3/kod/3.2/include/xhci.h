// --- PLIK: include/xhci.h ---
// Kontroler USB w standardzie xHCI ("eXtensible Host Controller Interface").
#ifndef XHCI_H_INCLUDED
#define XHCI_H_INCLUDED

// REJESTRY MOŻLIWOŚCI (tylko do odczytu) - leżą na samym początku obszaru MMIO.
// Kontroler opowiada w nich o sobie: ile ma portów, ile urządzeń obsłuży, gdzie szukać reszty.
typedef struct {
    // 0x00: bity 0-7 = długość tego bloku (czyli przesunięcie rejestrów operacyjnych),
    //       bity 16-31 = wersja standardu (0x0100 = 1.0). Czytamy ZAWSZE całe 32-bitowe słowo:
    //       rejestry urządzeń nie muszą obsługiwać odczytu po bajcie (QEMU przy odczycie
    //       samych dwóch górnych bajtów oddaje zero).
    unsigned int   caplength_version;
    unsigned int   hcsparams1;      // 0x04: liczba slotów (bity 0-7), przerwań (8-18), portów (24-31)
    unsigned int   hcsparams2;      // 0x08: m.in. ile stron "brudnopisu" kontroler chce od nas dostać
    unsigned int   hcsparams3;      // 0x0C
    unsigned int   hccparams1;      // 0x10: bit 0 = adresy 64-bitowe, bit 2 = konteksty 64-bajtowe, bity 16-31 = gdzie są rozszerzenia
    unsigned int   dboff;           // 0x14: przesunięcie tablicy "dzwonków"
    unsigned int   rtsoff;          // 0x18: przesunięcie rejestrów czasu pracy (przerwania)
    unsigned int   hccparams2;      // 0x1C
} __attribute__((packed)) XhciCapRegs;

#define XHCI_CAPLENGTH(cap)  ((cap)->caplength_version & 0xFF)
#define XHCI_VERSION(cap)    ((cap)->caplength_version >> 16)

// REJESTRY OPERACYJNE - tu wydajemy polecenia całemu kontrolerowi
typedef struct {
    volatile unsigned int usbcmd;       // 0x00: polecenia (bit 0 = pracuj, bit 1 = reset, bit 2 = zgłaszaj przerwania)
    volatile unsigned int usbsts;       // 0x04: stan (bit 0 = zatrzymany, bit 11 = jeszcze niegotowy)
    volatile unsigned int pagesize;     // 0x08
    unsigned int reserved1[2];
    volatile unsigned int dnctrl;       // 0x14
    volatile unsigned int crcr_low;     // 0x18: adres pierścienia poleceń (rozdział 3.2)
    volatile unsigned int crcr_high;
    unsigned int reserved2[4];
    volatile unsigned int dcbaap_low;   // 0x30: adres tablicy kontekstów urządzeń (rozdział 3.3)
    volatile unsigned int dcbaap_high;
    volatile unsigned int config;       // 0x38: ile slotów włączamy
} __attribute__((packed)) XhciOpRegs;

// Rejestry jednego portu: cztery słowa, zestawy leżą jeden za drugim od przesunięcia 0x400
typedef struct {
    volatile unsigned int portsc;       // Stan i sterowanie portu
    volatile unsigned int portpmsc;
    volatile unsigned int portli;
    volatile unsigned int porthlpmc;
} __attribute__((packed)) XhciPortRegs;

#define XHCI_CMD_RUN        (1u << 0)
#define XHCI_CMD_RESET      (1u << 1)
#define XHCI_CMD_INTE       (1u << 2)
#define XHCI_STS_HALTED     (1u << 0)
#define XHCI_STS_EINT       (1u << 3)
#define XHCI_STS_NOT_READY  (1u << 11)

#define PORT_CONNECTED      (1u << 0)       // CCS: coś jest wetknięte
#define PORT_ENABLED        (1u << 1)       // PED: port przenosi dane
#define PORT_RESET          (1u << 4)       // PR: trwa reset portu
#define PORT_POWER          (1u << 9)       // PP: gniazdo ma zasilanie
#define PORT_SPEED(portsc)  (((portsc) >> 10) & 0x0F)
#define PORT_LINK(portsc)   (((portsc) >> 5) & 0x0F)

// REJESTRY "CZASU PRACY": zestaw dla każdego źródła przerwań, pierwszy leży pod przesunięciem 0x20
typedef struct {
    volatile unsigned int iman;         // Bit 0 = zgłoszenie czeka (gaszone wpisaniem 1), bit 1 = zgłaszaj przerwania
    volatile unsigned int imod;         // Hamulec: najmniejszy odstęp między przerwaniami
    volatile unsigned int erstsz;       // Ile odcinków ma pierścień zdarzeń
    unsigned int reserved;
    volatile unsigned int erstba_low;   // Adres tabeli odcinków pierścienia zdarzeń
    volatile unsigned int erstba_high;
    volatile unsigned int erdp_low;     // Dokąd doczytaliśmy pierścień zdarzeń (bit 3: "obsługa trwa")
    volatile unsigned int erdp_high;
} __attribute__((packed)) XhciInterrupter;

// TRB ("Transfer Request Block"): jedna kartka w pierścieniu. Zawsze 16 bajtów.
// Znaczenie pól zależy od rodzaju kartki; wspólne są: bit 0 pola control (bit cyklu)
// i bity 10-15 (rodzaj kartki).
typedef struct {
    volatile unsigned int param_low;
    volatile unsigned int param_high;
    volatile unsigned int status;
    volatile unsigned int control;
} __attribute__((packed)) Trb;

#define TRB_CYCLE           (1u << 0)
#define TRB_TOGGLE_CYCLE    (1u << 1)       // W kartce "Link": po przejściu odwróć bit cyklu
#define TRB_TYPE(n)         ((unsigned int)(n) << 10)
#define TRB_GET_TYPE(ctrl)  (((ctrl) >> 10) & 0x3F)

#define TRB_LINK            6       // "Ciąg dalszy pod adresem..." - zamyka pierścień w koło
#define TRB_NOOP_COMMAND    23      // Polecenie "nic nie rób, tylko potwierdź"
#define TRB_EV_TRANSFER     32      // Zdarzenie: skończyłem przesyłanie danych
#define TRB_EV_COMMAND      33      // Zdarzenie: wykonałem polecenie
#define TRB_EV_PORT         34      // Zdarzenie: coś się zmieniło w porcie

#define RING_TRBS           256     // Kartek w jednej stronie pamięci (4096 / 16)
#define COMPLETION_SUCCESS  1

// Bity "zmiana" w PORTSC (17-23): kontroler ustawia je, my gasimy wpisaniem jedynki
#define PORT_CHANGE_BITS    0x00FE0000u
#define PORT_CONNECT_CHANGE (1u << 17)

#define XHCI_MAX_PORTS 32                   // Tyle portów zapamiętujemy (kontroler może mieć do 255)

extern int xhci_found;                      // 1 = znaleźliśmy kontroler i przeszedł reset
void xhci_init();                           // Szuka kontrolera, przejmuje go od BIOS-u, resetuje
void xhci_report();                         // Klawisz W: raport o kontrolerze i portach
extern int xhci_running;                    // 1 = kontroler pracuje, pierścienie działają
void xhci_probe_start();                    // Klawisz A: sonda - 600 poleceń "nic nie rób" z pomiarem czasu

#endif
