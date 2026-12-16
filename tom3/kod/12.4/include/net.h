// --- PLIK: include/net.h ---
// Poczta Królewska: bufory pakietów, karta sieciowa widziana "z góry" i warstwa Ethernet
#ifndef NET_H_INCLUDED
#define NET_H_INCLUDED

// ---------------------------------------------------------------------
// KOLEJNOŚĆ BAJTÓW. W sieci liczby wielobajtowe idą "od najstarszego bajtu" (big-endian),
// nasz procesor trzyma je odwrotnie. Każdą liczbę z nagłówka trzeba więc odwrócić.
// ---------------------------------------------------------------------
static inline unsigned short htons(unsigned short value) { return (unsigned short)((value >> 8) | (value << 8)); }
static inline unsigned int htonl(unsigned int value) {
    return ((value & 0x000000FFu) << 24) | ((value & 0x0000FF00u) << 8) | ((value & 0x00FF0000u) >> 8) | ((value & 0xFF000000u) >> 24);
}
#define ntohs htons     // Odwracanie jest swoją własną odwrotnością
#define ntohl htonl

// ---------------------------------------------------------------------
// BUFOR PAKIETU. Jedna paczka w drodze przez warstwy. Dane nie zaczynają się na początku
// magazynu: z przodu zostawiamy zapas (NET_HEADROOM), żeby każda warstwa mogła DOKLEIĆ
// swój nagłówek przed danymi bez przesuwania czegokolwiek.
//
//   storage                 data                 data + length
//      |<---- zapas ---->|<------ pakiet ------>|
// ---------------------------------------------------------------------
#define NET_BUFFER_SIZE 1664            // Zapas + największa ramka Ethernet (1514 bajtów) z marginesem
#define NET_HEADROOM    96              // Miejsce na nagłówki: Ethernet 14 + IP 20 + TCP do 60

typedef struct NetBuf {
    struct NetBuf* next;                // Do wiązania buforów w listy (pula wolnych, kolejki)
    unsigned char* data;                // Początek tego, co w tej chwili jest "pakietem"
    int length;                         // Długość pakietu w bajtach
    unsigned char* network_header;      // Odbiór: gdzie zaczynał się nagłówek IP (potrzebny wiadomościom ICMP o błędach)
    unsigned char storage[NET_BUFFER_SIZE];
} NetBuf;

NetBuf* netbuf_alloc(void);             // Pusty bufor z zapasem z przodu; 0 = pula wyczerpana
void netbuf_free(NetBuf* buffer);
unsigned char* netbuf_put(NetBuf* buffer, int bytes);   // Dopisuje miejsce NA KOŃCU (dane)
unsigned char* netbuf_push(NetBuf* buffer, int bytes);  // Dokleja miejsce Z PRZODU (nagłówek przy wysyłaniu)
unsigned char* netbuf_pull(NetBuf* buffer, int bytes);  // Zdejmuje nagłówek z przodu (przy odbiorze); 0 = pakiet za krótki

// ---------------------------------------------------------------------
// KARTA SIECIOWA widziana przez resztę systemu: cztery funkcje i adres.
// Stos sieciowy nie wie, czy pod spodem jest e1000, czy cokolwiek innego.
// ---------------------------------------------------------------------
typedef struct {
    const char* name;
    unsigned char mac[6];
    int (*send)(const unsigned char* frame, int length);   // 1 = przyjęta do wysłania
    void (*poll)(void);                 // Wybiera z karty odebrane ramki (woła net_receive dla każdej)
    int (*link_up)(void);               // 1 = kabel podłączony
    void (*report)(void);
} NetDevice;

void net_init(void);
void net_register_device(NetDevice* device);
void net_wake(void);                    // Z przerwania karty: "jest robota" - budzi wątek poczmistrza
void net_receive(const unsigned char* frame, int length);   // Sterownik oddaje odebraną ramkę
void net_report(void);
void net_timer_register(void (*function)(void));          // Funkcja wołana co 100 ms przez wątek zegarmistrza sieci
extern int siec_gotowa;                 // 1 = karta sieciowa działa
extern unsigned char my_mac[6];

// ---------------------------------------------------------------------
// ETHERNET: 14 bajtów nagłówka - adresat, nadawca, rodzaj zawartości
// ---------------------------------------------------------------------
#define ETH_HEADER      14
#define ETH_MIN_FRAME   60              // Najkrótsza ramka (bez sumy kontrolnej, którą dopisuje karta)
#define ETH_MAX_FRAME   1514
#define ETH_TYPE_IPV4   0x0800
#define ETH_TYPE_ARP    0x0806
#define ETH_TYPE_TEST   0x88B5          // Numer zarezerwowany przez IEEE dla lokalnych eksperymentów

extern const unsigned char eth_broadcast[6];

// Odbiorca ramek danego rodzaju. Dostaje bufor BEZ nagłówka Ethernet i od tej chwili
// odpowiada za jego zwolnienie.
typedef void (*EthHandler)(NetBuf* buffer, const unsigned char* source_mac);
void eth_register(unsigned short ethertype, EthHandler handler, const char* name);

// Dokleja nagłówek, uzupełnia do 60 bajtów i oddaje karcie. Bufor zawsze przechodzi
// na własność tej funkcji (zwalnia go także przy błędzie). 1 = wysłano.
int eth_send(NetBuf* buffer, const unsigned char* destination_mac, unsigned short ethertype);

void net_test_frame(void);              // Rozkaz "ramka": ramka próbna do wszystkich
void net_set_loss(int every);           // Rozkaz "psuj N": gub co N-tą ramkę z segmentem TCP, w każdą stronę (0 = nie gub)

#endif
