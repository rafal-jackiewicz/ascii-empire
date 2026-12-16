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

#define TRB_NORMAL          1       // Zwykła przesyłka danych (punkty masowe i przerwaniowe)
#define TRB_SETUP_STAGE     2       // Przesyłanie sterujące, etap 1: osiem bajtów prośby
#define TRB_DATA_STAGE      3       // Etap 2: dane (nie zawsze występuje)
#define TRB_STATUS_STAGE    4       // Etap 3: potwierdzenie w przeciwną stronę
#define TRB_ENABLE_SLOT     9       // Polecenie: przydziel slot nowemu urządzeniu
#define TRB_DISABLE_SLOT    10      // Polecenie: zwolnij slot
#define TRB_ADDRESS_DEVICE  11      // Polecenie: nadaj urządzeniu adres
#define TRB_CONFIGURE_EP    12      // Polecenie: dodaj punkty końcowe opisane w kontekście wejściowym
#define TRB_EVALUATE_CTX    13      // Polecenie: przeczytaj poprawiony kontekst
#define TRB_RESET_ENDPOINT  14      // Polecenie: odblokuj punkt końcowy po błędzie
#define TRB_SET_DEQUEUE     16      // Polecenie: zacznij czytać pierścień od wskazanej kartki

#define TRB_ISP             (1u << 2)       // "Zgłoś zdarzenie także wtedy, gdy przyjdzie mniej danych"
#define TRB_IOC             (1u << 5)       // "Zgłoś zdarzenie, gdy skończysz tę kartkę"
#define TRB_IDT             (1u << 6)       // Dane leżą w samej kartce (etap Setup)
#define TRB_DIR_IN          (1u << 16)      // Kierunek: od urządzenia do komputera

#define RING_TRBS           256     // Kartek w jednej stronie pamięci (4096 / 16)
#define COMPLETION_SUCCESS  1
#define COMPLETION_SHORT    13      // Przyszło mniej bajtów, niż zamówiliśmy - dla nas to też sukces

// Bity "zmiana" w PORTSC (17-23): kontroler ustawia je, my gasimy wpisaniem jedynki
#define PORT_CHANGE_BITS    0x00FE0000u
#define PORT_CONNECT_CHANGE (1u << 17)

#define XHCI_MAX_PORTS 32                   // Tyle portów zapamiętujemy (kontroler może mieć do 255)

extern int xhci_found;                      // 1 = znaleźliśmy kontroler i przeszedł reset
void xhci_init();                           // Szuka kontrolera, przejmuje go od BIOS-u, resetuje
void xhci_report();                         // Klawisz W: raport o kontrolerze i portach
// --- Usługi dla warstwy USB (plik usb.c) ---
unsigned int xhci_port_count();
int  xhci_port_connected(unsigned int port);            // Czy w porcie coś tkwi
int  xhci_port_take_change(unsigned int port);          // 1 = od ostatniego pytania coś wetknięto lub wyjęto
int  xhci_port_version(unsigned int port);              // 2 albo 3 (wydanie USB, do którego należy port)
int  xhci_port_reset(unsigned int port, unsigned int* speed);       // Reset portu; oddaje prędkość urządzenia
unsigned int xhci_open_device(unsigned int port, unsigned int speed, unsigned int packet_size);   // Slot + adres; 0 = porażka
int  xhci_set_packet_size(unsigned int slot, unsigned int packet_size);
unsigned int xhci_device_address(unsigned int slot);    // Adres USB nadany przez kontroler
void xhci_close_device(unsigned int slot);
// Punkty końcowe masowe (rozdział 13.2): otwarcie pary i pojedyncza przesyłka do 4096 bajtów
int  xhci_open_bulk(unsigned int slot, unsigned char out_address, unsigned int out_packet,
                    unsigned char in_address, unsigned int in_packet);
int  xhci_bulk(unsigned int slot, int to_computer, void* data, unsigned int length, unsigned int timeout_ms);
// Przesyłanie sterujące: osiem bajtów prośby i ewentualne dane. Zwraca liczbę przesłanych
// bajtów danych albo -1. Kierunek danych wynika z bitu 7 pola request_type.
int  xhci_control(unsigned int slot, unsigned char request_type, unsigned char request,
                  unsigned short value, unsigned short index, void* data, unsigned short length);
// Otwiera punkt końcowy przerwaniowy "do komputera" i zaczyna nasłuch. Każdą przesyłkę od
// urządzenia dostaje funkcja 'callback' - wołana Z PRZERWANIA, więc musi być krótka.
typedef void (*XhciDataCallback)(void* context, const unsigned char* data, unsigned int length);
int  xhci_open_interrupt_in(unsigned int slot, unsigned int speed, unsigned char endpoint_address,
                            unsigned int max_packet_size, unsigned char interval,
                            XhciDataCallback callback, void* context);
const char* xhci_speed_name(unsigned int speed);

extern int xhci_running;                    // 1 = kontroler pracuje, pierścienie działają
void xhci_probe_start();                    // Klawisz A: sonda - 600 poleceń "nic nie rób" z pomiarem czasu

#endif
