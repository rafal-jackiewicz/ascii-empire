// --- PLIK: include/ahci.h ---
// Nowy Magazyn: kontroler dysków AHCI (SATA)
#ifndef AHCI_H_INCLUDED
#define AHCI_H_INCLUDED

// Rejestry kontrolera (wspólne dla wszystkich portów). Kontroler nie ma portów wejścia-wyjścia:
// jego rejestry są widoczne jako zwykła PAMIĘĆ pod adresem, który podaje magistrala PCI.
// Słowo "volatile" jest tu obowiązkowe - każdy odczyt i zapis musi naprawdę trafić do urządzenia.
typedef volatile struct {
    unsigned int cap;           // 0x00  Możliwości kontrolera (m.in. liczba portów)
    unsigned int ghc;           // 0x04  Sterowanie ogólne (włączenie trybu AHCI, przerwania)
    unsigned int is;            // 0x08  Które porty zgłaszają przerwanie
    unsigned int pi;            // 0x0C  Które porty w ogóle istnieją (jeden bit na port)
    unsigned int vs;            // 0x10  Wersja standardu AHCI
    unsigned int reserved[59];  // 0x14 - 0xFF
} AhciController;

// Rejestry jednego portu (każdy port to jedno złącze SATA). Zaczynają się od adresu 0x100
// i zajmują po 0x80 bajtów na port.
typedef volatile struct {
    unsigned int clb;           // 0x00  Adres FIZYCZNY listy poleceń
    unsigned int clbu;          // 0x04  (górne 32 bity - u nas zawsze 0)
    unsigned int fb;            // 0x08  Adres FIZYCZNY obszaru na odpowiedzi dysku
    unsigned int fbu;           // 0x0C
    unsigned int is;            // 0x10  Przyczyny przerwania
    unsigned int ie;            // 0x14  Które przyczyny mają wywoływać przerwanie
    unsigned int cmd;           // 0x18  Sterowanie portem (start, stop)
    unsigned int reserved0;     // 0x1C
    unsigned int tfd;           // 0x20  Stan dysku: zajęty, błąd (jak port 0x1F7 w starym ATA)
    unsigned int sig;           // 0x24  Sygnatura: co jest podłączone
    unsigned int ssts;          // 0x28  Stan łącza SATA
    unsigned int sctl;          // 0x2C
    unsigned int serr;          // 0x30  Błędy łącza
    unsigned int sact;          // 0x34
    unsigned int ci;            // 0x38  Wydane polecenia (jeden bit na polecenie)
    unsigned int reserved1[17]; // 0x3C - 0x7F
} AhciPort;

#define AHCI_SIGNATURE_DISK  0x00000101     // Zwykły dysk SATA
#define AHCI_SIGNATURE_ATAPI 0xEB140101     // Napęd optyczny

extern int ahci_found;          // 1 = w komputerze jest kontroler AHCI
extern int ahci_disk_port;      // Numer portu z dyskiem SATA (-1 = brak)

void ahci_init();               // Szuka kontrolera na magistrali PCI i ogląda jego porty
void ahci_report();             // Wypisuje do dziennika stan kontrolera i portów (klawisz F5)

#endif
