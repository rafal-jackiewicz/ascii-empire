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

#define XHCI_MAX_PORTS 32                   // Tyle portów zapamiętujemy (kontroler może mieć do 255)

extern int xhci_found;                      // 1 = znaleźliśmy kontroler i przeszedł reset
void xhci_init();                           // Szuka kontrolera, przejmuje go od BIOS-u, resetuje
void xhci_report();                         // Klawisz W: raport o kontrolerze i portach

#endif
