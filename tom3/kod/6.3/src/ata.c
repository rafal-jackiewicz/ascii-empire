// --- PLIK: src/ata.c ---
// Sterownik dysku ATA (PIO, LBA28)

#include "io.h"
#include "ata.h"
#include "block.h"
#include "sync.h"

static Mutex ata_mutex;         // Jedna rozmowa z dyskiem naraz

// STEROWNIK DYSKU ATA (PIO, LBA28)
int dysk_gotowy = 0;   // 1 = na złączu IDE Primary Master odpowiada dysk twardy

// Czy Magazynier w ogóle istnieje? Wybieramy dysk Master i patrzymy na port statusu.
// Pusty kontroler odpowiada samymi zerami (0x00) albo samymi jedynkami (0xFF).
void ata_init() {
    mutex_init(&ata_mutex, "dysk ATA");
    port_byte_out(0x1F6, 0xE0);                 // Wybierz dysk Master, tryb LBA
    unsigned char status = port_byte_in(0x1F7);
    dysk_gotowy = (status != 0x00 && status != 0xFF);
}

// Czekamy, aż Magazynier skończy poprzednie zadanie (bit BSY = 0x80 zgaśnie).
// Zwraca 1 = wolny, 0 = nie doczekaliśmy się (limit prób chroni grę przed zawieszeniem).
int ata_wait_not_busy() {
    for (int i = 0; i < 1000000; i++) {
        if ((port_byte_in(0x1F7) & 0x80) == 0) return 1;
    }
    return 0;
}

// Czekamy na komunikat "wózek gotowy": BSY (0x80) zgaszony i DRQ (0x08) zapalony.
// Bit 0 (ERR = 0x01) oznacza, że dysk odrzucił polecenie.
int ata_wait_ready() {
    for (int i = 0; i < 1000000; i++) {
        unsigned char status = port_byte_in(0x1F7);
        if (status & 0x80) continue;        // Wciąż zajęty - pytamy dalej
        if (status & 0x01) return 0;        // Błąd!
        if (status & 0x08) return 1;        // Gotowy na transfer danych
    }
    return 0;                               // Limit prób wyczerpany
}

// Wspólna część odczytu i zapisu: adres sektora + komenda
void ata_send_command(unsigned int lba, unsigned char command) {
    // A. Wybieramy Dysk Główny (Master) i włączamy tryb LBA (Wartość 0xE0).
    // Dorzucamy do tego najwyższe 4 bity naszego adresu LBA.
    port_byte_out(0x1F6, 0xE0 | ((lba >> 24) & 0x0F));

    // B. Wysyłamy informację: "Chodzi o dokładnie 1 sektor"
    port_byte_out(0x1F2, 1);

    // C. Wysyłamy adres sektora podzielony na mniejsze kawałki
    port_byte_out(0x1F3, (unsigned char)lba);
    port_byte_out(0x1F4, (unsigned char)(lba >> 8));
    port_byte_out(0x1F5, (unsigned char)(lba >> 16));

    // D. Komenda: 0x20 = CZYTAJ, 0x30 = ZAPISZ
    port_byte_out(0x1F7, command);
}

// ODCZYT SEKTORA (Load)
// Pobiera 512 bajtów z podanego LBA i zapisuje do tablicy w pamięci RAM.
// Zwraca 1, gdy się udało, 0 w razie porażki.
int ata_lba_read(unsigned int lba, unsigned short* buffer) {
    if (!dysk_gotowy || !ata_wait_not_busy()) return 0;

    ata_send_command(lba, 0x20);
    if (!ata_wait_ready()) return 0;        // Czekamy na Magazyniera

    // Odbieramy towar z taśmociągu (Port 0x1F0).
    // Czytamy 256 razy po 2 bajty = 512 bajtów (pełny sektor).
    for (int i = 0; i < 256; i++) {
        buffer[i] = port_word_in(0x1F0);
    }
    return 1;
}

// ZAPIS SEKTORA (Save)
// Bierze 512 bajtów z RAM i wgniata je w magnetyczny talerz dysku.
int ata_lba_write(unsigned int lba, unsigned short* buffer) {
    if (!dysk_gotowy || !ata_wait_not_busy()) return 0;

    ata_send_command(lba, 0x30);
    if (!ata_wait_ready()) return 0;

    // Upychamy nasz bufor z RAM-u na rurę transferową
    for (int i = 0; i < 256; i++) {
        port_word_out(0x1F0, buffer[i]);
    }

    // Magazynier dopiero teraz wiezie paczkę na półkę. Czekamy, aż skończy,
    // i każemy mu opróżnić podręczny schowek (komenda 0xE7 = FLUSH CACHE),
    // żeby dane NAPRAWDĘ wylądowały na talerzu, zanim ktoś wyłączy prąd.
    if (!ata_wait_not_busy()) return 0;
    port_byte_out(0x1F7, 0xE7);
    return ata_wait_not_busy();
}

// Stary Magazynier jako urządzenie blokowe: dwie funkcje o umówionym kształcie
static int ata_block_read(unsigned int lba, void* buffer) {
    mutex_lock(&ata_mutex);
    int ok = ata_lba_read(lba, (unsigned short*)buffer);
    mutex_unlock(&ata_mutex);
    return ok;
}

static int ata_block_write(unsigned int lba, const void* buffer) {
    mutex_lock(&ata_mutex);
    int ok = ata_lba_write(lba, (unsigned short*)buffer);
    mutex_unlock(&ata_mutex);
    return ok;
}

// (Stary sterownik opróżnia schowek dysku po każdym sektorze, więc osobnej funkcji flush nie potrzebuje.)
BlockDevice ata_device = { "ATA (PIO)", ata_block_read, ata_block_write, 0 };
