// --- PLIK: include/rtl.h ---
// Karty sieciowe Realtek pracujące na PIERŚCIENIACH OPISÓW (tryb "C+"): rejestry i opis ramki.
// Rozdział 13.7: karta RTL8139C+ (taką emuluje QEMU). Rozdział 13.8: odmiana gigabitowa RTL8168 (laptop).
#ifndef RTL_H_INCLUDED
#define RTL_H_INCLUDED

// Rejestry - przesunięcia w obszarze 256 bajtów. Uwaga: mają RÓŻNE szerokości (8, 16, 32 bity).
#define RTL_IDR0        0x00    // 6 x 8 bitów: adres MAC
#define RTL_TNPDS       0x20    // 64 bity: adres pierścienia nadawczego
#define RTL_CHIPCMD     0x37    // 8 bitów: bit 4 = reset, bit 3 = odbiornik, bit 2 = nadajnik
#define RTL_IMR         0x3C    // 16 bitów: które przyczyny przerwań są włączone
#define RTL_ISR         0x3E    // 16 bitów: przyczyny przerwania (kasuje się je wpisaniem jedynki)
#define RTL_TCR         0x40    // 32 bity: ustawienia nadajnika
#define RTL_RCR         0x44    // 32 bity: ustawienia odbiornika - jakie ramki przyjmować
#define RTL_CFG9346     0x50    // 8 bitów: 0xC0 = odblokuj rejestry konfiguracji, 0x00 = zablokuj
#define RTL_MSR         0x58    // 8 bitów: stan łącza; bit 2 = 1 znaczy BRAK łącza (odwrotnie niż zwykle)
#define RTL_TPPOLL      0xD9    // 8 bitów: bit 6 = "w pierścieniu nadawczym jest coś do wysłania"
#define RTL_CPCR        0xE0    // 16 bitów: bit 0 = nadawanie przez pierścień, bit 1 = odbiór przez pierścień
#define RTL_RDSAR       0xE4    // 64 bity: adres pierścienia odbiorczego

// Rejestry, które ma tylko odmiana gigabitowa (RTL8168) - albo ma je w innym miejscu (rozdział 13.8)
#define RTL_G_TPPOLL    0x38    // 8 bitów: to samo co TPPOLL, pod innym adresem
#define RTL_G_PHYSTATUS 0x6C    // 8 bitów: bit 1 = łącze jest; bit 4 = 1000 Mb/s, bit 3 = 100, bit 2 = 10; bit 0 = pełny dupleks
#define RTL_G_PMCH      0x6F    // 8 bitów: zasilanie części nadawczo-odbiorczej; bity 6-7 = włączone
#define RTL_G_PHY       0xB8    // 32 bity: okienko do rejestrów układu łącza (PHY)
#define RTL_G_RXMAX     0xDA    // 16 bitów: najdłuższa przyjmowana ramka
#define RTL_G_TXMAX     0xEC    // 8 bitów: próg nadawania, w jednostkach po 128 bajtów

// Przyczyny przerwań (wspólne numery bitów dla IMR i ISR)
#define RTL_INT_ROK     0x0001  // Odebrano ramkę
#define RTL_INT_RER     0x0002  // Błąd odbioru
#define RTL_INT_TOK     0x0004  // Ramka wysłana
#define RTL_INT_TER     0x0008  // Błąd wysyłania
#define RTL_INT_RDU     0x0010  // W pierścieniu odbiorczym zabrakło wolnych opisów
#define RTL_INT_LINK    0x0020  // Zmienił się stan łącza

// OPIS RAMKI ("deskryptor"): 16 bajtów, ten sam układ dla odbioru i nadawania.
// Najważniejszy jest bit 31 pierwszego słowa: CZYJ jest opis. 1 = karty, 0 = nasz.
typedef struct {
    unsigned int flags;             // Bity sterujące (niżej) i długość w dolnych bitach
    unsigned int vlan;              // Znaczniki sieci wirtualnych - nie używamy
    unsigned int address_low;       // Adres FIZYCZNY bufora
    unsigned int address_high;
} __attribute__((packed)) RtlDescriptor;

#define RTL_OWN     0x80000000u     // Opis należy do karty
#define RTL_EOR     0x40000000u     // Ostatni opis pierścienia: po nim karta wraca na początek
#define RTL_FS      0x20000000u     // W tym buforze zaczyna się ramka
#define RTL_LS      0x10000000u     // W tym buforze kończy się ramka
#define RTL_RX_RES  0x00100000u     // Odbiór: ramka z błędem (RTL8139C+: bit 20)
#define RTL_G_RX_RES 0x00200000u    // To samo w odmianie gigabitowej: bit 21

void rtl_init(void);

#endif
