// --- PLIK: kernel.c ---
#include "font.h"

// ZŁOTA FUNKCJA I/O: Rozmowa ze sprzętem
// Używamy wstawki (inline assembly), by procesor x86 wysłał 'data' do skrzynki 'port'
static inline void port_byte_out(unsigned short port, unsigned char data) {
    __asm__ volatile("out %%al, %%dx" : : "a" (data), "d" (port));
}

// ZŁOTA FUNKCJA I/O DO CZYTANIA
// Odwrotność poprzedniej funkcji. Pobiera 1 bajt ze wskazanej skrzynki (portu).
static inline unsigned char port_byte_in(unsigned short port) {
    unsigned char result;
    __asm__ volatile("in %%dx, %%al" : "=a" (result) : "d" (port));
    return result;
}

// STRUKTURY DANYCH DLA IDT
// Wpis (deskryptor) w książce IDT - to bardzo specyficzny format narzucony przez Intela
struct idt_entry {
    unsigned short base_lo; // Niższe 16 bitów adresu funkcji
    unsigned short sel;     // Segment kodu (u nas to 0x08, bo tak ustawiliśmy w GDT)
    unsigned char always0;  // Ten bajt zawsze musi być zerem
    unsigned char flags;    // Flagi (kto ma prawo dzwonić)
    unsigned short base_hi; // Wyższe 16 bitów adresu funkcji
} __attribute__((packed));  // Zabraniamy kompilatorowi dodawać ukryte "odstępy" do struktury

struct idt_ptr {
    unsigned short limit;   // Rozmiar całej książki telefonicznej IDT
    unsigned int base;      // Jej adres początkowy w pamięci
} __attribute__((packed));

// Rezerwujemy pamięć na 256 wpisów w naszej Książce Procedur
struct idt_entry idt[256];
struct idt_ptr idt_reg;

// Pamiętasz EXTERN z asemblera? Tu deklarujemy punkt wejścia z pliku interrupts.asm.
extern void isr50();
extern void isr32();
extern void isr33();
extern void isr44();

// Funkcja zapisująca adres funkcji obsługi pod konkretną pozycją (n) w IDT
void set_idt_gate(int n, unsigned int handler) {
    idt[n].base_lo = handler & 0xFFFF;
    idt[n].sel = 0x08;      // 0x08 to zadeklarowany przez nas w GDT segment Kodu!
    idt[n].always0 = 0;
    idt[n].flags = 0x8E;    // 1 (obecny), 00 (Ring 0 - jądro), 0, 1110 (brama przerwania 32-bit)
    idt[n].base_hi = (handler >> 16) & 0xFFFF;
}

// EKRAN I RYSOWANIE (bez zmian względem rozdziału 3.2)
int width = 1024;
int height = 768;
int bytes_per_pixel = 3;
volatile unsigned char *vram; // Wskaźnik na pamięć ekranu

void draw_symbol(int pos_x, int pos_y, unsigned char* bitmap, int r, int g, int b) {
    for (int row = 0; row < 16; row++) {
        unsigned char row_data = bitmap[row];
        for (int col = 0; col < 8; col++) {
            if (row_data & (128 >> col)) {
                int pixel_x = pos_x + col;
                int pixel_y = pos_y + row;
                int offset = (pixel_y * width + pixel_x) * bytes_per_pixel;
                vram[offset]     = b; // Niebieski
                vram[offset + 1] = g; // Zielony
                vram[offset + 2] = r; // Czerwony
            }
        }
    }
}

// LOGIKA NASZEGO TESTOWEGO PRZERWANIA W JĘZYKU C
// Gdy wywołamy przerwanie nr 50, procesor wyląduje dokładnie w tym miejscu!
void isr50_handler_c() {
    // Rysujemy czerwone "S" w lewym górnym rogu ekranu, żebyśmy wiedzieli, że przerwanie zadziałało!
    draw_symbol(10, 10, font_S, 255, 0, 0);
}

// NASZA TABLICA Z KRESKAMI
// Słowo "volatile" jest tu krytyczne! Mówimy kompilatorowi: "Zważaj, ta zmienna
// może zostać zmieniona w każdej chwili przez niewidzialne przerwanie sprzętowe w tle!"
volatile unsigned int global_ticks = 0;

// REAKCJA NA DZWONEK ZEGARA
void timer_handler_c() {
    global_ticks++; // Tyk! Stawiamy kreskę.

    // BARDZO WAŻNE: Po każdym odebranym przerwaniu sprzętowym musimy wysłać
    // do Recepcjonistki (PIC) komunikat: "Zrozumiałem, sprawa załatwiona".
    // Robimy to wysyłając sygnał EOI (End of Interrupt - wartość 0x20) na port 0x20.
    // Bez tego PIC zablokuje wszystkie kolejne dzwonki na wieki!
    port_byte_out(0x20, 0x20);
}

// INICJALIZACJA WIEŻY ZEGAROWEJ
void init_timer(int hz) {
    int divisor = 1193180 / hz; // Wyliczamy, jak bardzo spowolnić kwarc

    // Wysyłamy komendę 0x36 na port kontrolny 0x43. Oznacza to:
    // "Ustaw kanał 0, tryb powtarzalny, i przygotuj się na przyjęcie dzielnika w dwóch kawałkach"
    port_byte_out(0x43, 0x36);

    // Rozbijamy nasz dzielnik (11931) na dwa jednobajtowe pakiety i wysyłamy na port 0x40.
    // Najpierw młodsze 8 bitów (LOW), potem starsze 8 bitów (HIGH).
    port_byte_out(0x40, divisor & 0xFF);
    port_byte_out(0x40, (divisor >> 8) & 0xFF);
}

// POTĘŻNA FUNKCJA SYSTEMOWA: SLEEP
void sleep(int ticks) {
    // Obliczamy, przy ilu kreskach na tablicy nasza drzemka się zakończy
    unsigned int end_ticks = global_ticks + ticks;

    // Kręcimy się w kółko, dopóki zegar w tle nie doliczy do tego momentu
    while(global_ticks < end_ticks) {
        // Niczego nie blokujemy, przerwania nadal działają!
    }
}

// FLAGA ROZKAZU BUDOWY
// Zmienna sygnalizująca pętli głównej, że gracz wcisnął klawisz 'B'
volatile int action_build_city = 0;

// FUNKCJE DŹWIĘKOWE
// Włączanie dźwięku o podanej częstotliwości
void play_sound(unsigned int frequency) {
    // Wyliczamy dzielnik dla Kanału 2
    unsigned int divisor = 1193180 / frequency;

    // Konfigurujemy Kanał 2 układu PIT (0xB6 = Kanał 2, fala prostokątna)
    port_byte_out(0x43, 0xB6);
    port_byte_out(0x42, (unsigned char)(divisor & 0xFF));        // Młodszy bajt
    port_byte_out(0x42, (unsigned char)((divisor >> 8) & 0xFF)); // Starszy bajt

    // Otwieramy dźwiękoszczelne drzwi (Port 0x61)
    unsigned char tmp = port_byte_in(0x61); // Zawsze najpierw CZYTAMY!
    if (tmp != (tmp | 3)) {                 // Jeśli bity 0 i 1 nie są jeszcze ustawione...
        port_byte_out(0x61, tmp | 3);       // ...to je ustawiamy (włączamy dźwięk)
    }
}

// Wyłączanie dźwięku
void stop_sound() {
    unsigned char tmp = port_byte_in(0x61); // Zawsze najpierw CZYTAMY!
    // Maskujemy (zerujemy) dwa najmłodsze bity używając 0xFC (binarnie 11111100)
    port_byte_out(0x61, tmp & 0xFC);
}

// ZNAK GEODETY (Struktura Nagłówka Bloku)
typedef struct MemoryBlock {
    int size;                   // Rozmiar przydzielonej działki
    int is_free;                // Flaga: 1 = Wolna (Na sprzedaż), 0 = Zajęta
    struct MemoryBlock* next;   // Wskaźnik (droga) do następnej działki na stercie
} MemoryBlock;

// Definiujemy, że nasza Sterta (Heap) zaczyna się od adresu 1 Megabajta w RAM
#define HEAP_START 0x100000
MemoryBlock* free_list = (MemoryBlock*) HEAP_START;

// INICJALIZACJA STERTY
void init_heap() {
    // Tworzymy tzw. korzeń (dummy root). To mały, sztucznie zajęty blok, 
    // od którego Geodeta będzie zawsze zaczynał swoje poszukiwania.
    free_list->size = 0;
    free_list->is_free = 0; 
    free_list->next = 0; // Z początku nie ma żadnych innych działek (NULL)
}

// POTĘŻNA FUNKCJA SYSTEMOWA: MALLOC
void* malloc(int size) {
    MemoryBlock* current = free_list;
    
    // Geodeta idzie przez pole i sprawdza kolejne tabliczki
    while (current != 0) {
        // Jeśli znajdzie wolną działkę, która jest wystarczająco duża...
        if (current->is_free == 1 && current->size >= size) {
            current->is_free = 0; // ...zrywa napis "Wolne" (zajmuje działkę)
            
            // Oddaje żołnierzowi klucze do ziemi ZARAZ ZA tabliczką.
            // Zapis (current + 1) przesuwa adres pamięci o rozmiar struktury MemoryBlock.
            return (void*)(current + 1);
        }
        
        // Jeśli jesteśmy na ostatniej tabliczce i była zajęta...
        if (current->next == 0) {
            // ...tworzymy nową tabliczkę na samym końcu obozu!
            // Adres nowej to: Adres obecnej + Rozmiar tabliczki + Ziemia używana przez obecną.
            MemoryBlock* new_block = (MemoryBlock*)((char*)current + sizeof(MemoryBlock) + current->size);
            
            new_block->size = size;
            new_block->is_free = 0; // Nowy blok od razu oznaczamy jako zajęty
            new_block->next = 0;
            
            current->next = new_block; // Aktualizujemy ścieżkę (stary wskazuje na nowy)
            
            return (void*)(new_block + 1); // Zwracamy adres za nową tabliczką
        }
        
        // Idź do kolejnej tabliczki
        current = current->next;
    }
    return 0; // Tu nigdy nie dojdziemy: nasz Geodeta nie zna granic pola (świadome uproszczenie)
}

// POTĘŻNA FUNKCJA SYSTEMOWA: FREE
void free(void* ptr) {
    if (ptr == 0) return; // Zabezpieczenie przed błędem
    
    // Funkcja dostaje adres, gdzie stoi namiot. 
    // Aby znaleźć tabliczkę, musimy cofnąć się w pamięci o jeden krok!
    MemoryBlock* block = (MemoryBlock*)ptr - 1;
    
    block->is_free = 1; // Wywieszamy tabliczkę: "DZIAŁKA WOLNA!"
}

// =======================================================
// NOWOŚĆ: LOGIKA JEDNOSTEK (Struktura gry w pamięci Heap)
// =======================================================
typedef struct Unit {
    int x;
    int y;
    unsigned char* symbol_bitmap;
} Unit;

// Ostatnio zrekrutowana jednostka (żebyśmy mogli ją narysować)
Unit* zrekrutowany_wojownik = 0;

volatile int action_recruit_unit = 0; // Flaga zdarzenia

// ZŁOTE FUNKCJE I/O (16-bitowe)
// Dysk pracuje szybciej niż klawiatura - przesyła 2 bajty w jednym cyklu (tzw. Word).
static inline void port_word_out(unsigned short port, unsigned short data) {
    __asm__ volatile("out %%ax, %%dx" : : "a" (data), "d" (port));
}

static inline unsigned short port_word_in(unsigned short port) {
    unsigned short result;
    __asm__ volatile("in %%dx, %%ax" : "=a" (result) : "d" (port));
    return result;
}

// STEROWNIK DYSKU ATA (PIO, LBA28)
int dysk_gotowy = 0;   // 1 = na złączu IDE Primary Master odpowiada dysk twardy

// Czy Magazynier w ogóle istnieje? Wybieramy dysk Master i patrzymy na port statusu.
// Pusty kontroler odpowiada samymi zerami (0x00) albo samymi jedynkami (0xFF).
void ata_init() {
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

// ZŁOTE FUNKCJE I/O (32-bitowe)
// Magistrala PCI używa ogromnych, 32-bitowych słów (Double Word - w skrócie DWord / eax).
static inline void port_dword_out(unsigned short port, unsigned int data) {
    __asm__ volatile("out %%eax, %%dx" : : "a" (data), "d" (port));
}

static inline unsigned int port_dword_in(unsigned short port) {
    unsigned int result;
    __asm__ volatile("in %%dx, %%eax" : "=a" (result) : "d" (port));
    return result;
}

// ODPYTYWANIE MAGISTRALI PCI
// Konstruujemy skomplikowany adres i odbieramy 32-bitową odpowiedź
unsigned int pci_config_read(unsigned short bus, unsigned short slot, unsigned short func, unsigned char offset) {
    // Magiczna matematyka specyfikacji PCI (przesunięcia bitowe)
    unsigned int address = (unsigned int)((bus << 16) | (slot << 11) | (func << 8) | (offset & 0xFC) | ((unsigned int)0x80000000));
    
    port_dword_out(0xCF8, address);      // Wysyłamy zapytanie do Głównego Skryby (rejestry PCI)
    return port_dword_in(0xCFC);         // Odbieramy odpowiedź
}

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

// ZAPIS DO KONFIGURACJI PCI
// Bliźniak funkcji pci_config_read - tym razem wkładamy 32-bitową wartość do rejestru.
void pci_config_write(unsigned short bus, unsigned short slot, unsigned short func, unsigned char offset, unsigned int value) {
    unsigned int address = (unsigned int)((bus << 16) | (slot << 11) | (func << 8) | (offset & 0xFC) | ((unsigned int)0x80000000));
    port_dword_out(0xCF8, address);
    port_dword_out(0xCFC, value);
}

// STRUKTURY KARTY AMD PCnet (Wymagają rygorystycznego układu bitów!)
// Używamy 32-bitowego formatu struktur (tzw. SWSTYLE 2). Atrybut 'aligned(16)'
// sprawia, że każda struktura zaczyna się równo z granicą 16 bajtów.

// Koszyk w karuzeli (Deskryptor) - dokładnie 16 bajtów
struct BufferDescriptor {
    unsigned int address;   // Adres RAM, gdzie leży faktyczny pakiet
    unsigned int status;    // Bity 0-11: rozmiar bufora (ujemny, w kodzie U2), bity 12-15: jedynki,
                            // bit 31 (0x80000000): OWN - "koszyk należy teraz do karty"
    unsigned int msg_len;   // Długość ODEBRANEJ wiadomości (wypełnia karta)
    unsigned int reserved;
} __attribute__((packed, aligned(16)));

// Blok Inicjalizacyjny - dokładnie 28 bajtów
struct InitBlock {
    unsigned short mode;          // 0 = zwykła praca
    unsigned char rlen;           // Rozmiar karuzeli Rx (górne 4 bity = log2 liczby koszyków)
    unsigned char tlen;           // Rozmiar karuzeli Tx (górne 4 bity = log2 liczby koszyków)
    unsigned char mac[6];         // Nasz MAC
    unsigned short reserved;
    unsigned char logical_addr[8];
    unsigned int rx_ring;         // Wskaźnik na pierwszy koszyk odbiorczy
    unsigned int tx_ring;         // Wskaźnik na pierwszy koszyk nadawczy
} __attribute__((packed, aligned(16)));

// Struktura naszej surowej Ramki Ethernetowej
struct EthernetFrame {
    unsigned char dest_mac[6];
    unsigned char src_mac[6];
    unsigned short type;          // Np. 0x1337
    char payload[64];             // Nasza paczka ze złotem
} __attribute__((packed));

// REZERWACJA PAMIĘCI (Zmienne globalne dla Poczty)
#define RX_BUFFER_SIZE 1536       // Największa ramka Ethernet ma 1518 bajtów (z 4-bajtową sumą kontrolną) - bierzemy z zapasem

struct InitBlock pcnet_init_block;
volatile struct BufferDescriptor tx_desc; // Tylko jeden koszyk wysyłkowy dla prostoty
volatile struct BufferDescriptor rx_desc; // Tylko jeden koszyk odbiorczy
struct EthernetFrame tx_frame;            // Pakiet do wysłania
// Bufor odbiorczy MUSI pomieścić największą możliwą ramkę - karta wpisze do niego
// wszystko, co usłyszy na kablu, a nie tylko nasze małe paczki ze złotem!
unsigned char rx_buffer[RX_BUFFER_SIZE] __attribute__((aligned(16)));

volatile int gold = 100; // Skarbiec Wodza
volatile int action_trade = 0;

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
    rx_desc.address = (unsigned int)rx_buffer;
    rx_desc.msg_len = 0;
    rx_desc.status = pcnet_desc_status(RX_BUFFER_SIZE, 0);

    // F. Przygotowujemy koszyk nadawczy (Tx)
    tx_desc.address = (unsigned int)&tx_frame;
    tx_desc.msg_len = 0;
    tx_desc.status = 0; // Pusty, należy do nas

    // G. Wypełniamy Blok Inicjalizacyjny
    pcnet_init_block.mode = 0;
    pcnet_init_block.rlen = 0; // 0 oznacza długość karuzeli = 1 koszyk
    pcnet_init_block.tlen = 0;
    for (int i = 0; i < 6; i++) pcnet_init_block.mac[i] = my_mac[i];
    pcnet_init_block.reserved = 0;
    for (int i = 0; i < 8; i++) pcnet_init_block.logical_addr[i] = 0;
    pcnet_init_block.rx_ring = (unsigned int)&rx_desc;
    pcnet_init_block.tx_ring = (unsigned int)&tx_desc;

    // H. Podajemy karcie adres Bloku (w dwóch połówkach: rejestry CSR1 i CSR2)
    unsigned int init_addr = (unsigned int)&pcnet_init_block;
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

// WYŚLIJ GOŁĘBIA!
void send_trade_offer() {
    // Jeśli poprzedni gołąb jeszcze nie odleciał (koszyk wciąż należy do karty), rezygnujemy
    if (tx_desc.status & 0x80000000) return;

    // Zmniejszamy nasze złoto
    gold -= 50;

    // A. Budujemy paczkę dyplomatyczną
    for (int i = 0; i < 6; i++) tx_frame.dest_mac[i] = 0xFF; // Broadcast! Do wszystkich sąsiadów
    for (int i = 0; i < 6; i++) tx_frame.src_mac[i] = my_mac[i];

    tx_frame.type = 0x3713; // W kablu poleci 0x13, potem 0x37 - czyli sieciowe 0x1337

    // Wiadomość (Nasze "Złoto") - resztę paczki wypełniamy zerami
    for (int i = 0; i < 64; i++) tx_frame.payload[i] = 0;
    tx_frame.payload[0] = 'G'; tx_frame.payload[1] = 'O';
    tx_frame.payload[2] = 'L'; tx_frame.payload[3] = 'D';

    // B. Oddajemy koszyk Karcie Sieciowej:
    // OWN (dodaje go pcnet_desc_status) + STP i ENP (0x03000000 = początek i koniec pakietu w jednym koszyku)
    tx_desc.status = pcnet_desc_status(sizeof(struct EthernetFrame), 0x03000000);

    // C. Pukamy do okienka: bit TDMD (0x0008) w CSR0 = "Transmit Demand", czyli "wyślij natychmiast!"
    pcnet_write_csr(0, 0x0008);
}

// SKARBIEC NA EKRANIE
// Każda moneta w prawym górnym rogu to 50 sztuk złota. Rysujemy 8 miejsc:
// zajęte na złoto, puste kolorem oceanu (czyli zmazujemy wydane monety).
void draw_gold() {
    int coins = gold / 50;
    for (int i = 0; i < 8; i++) {
        if (i < coins) {
            draw_symbol(1000 - i * 12, 20, font_Coin, 255, 215, 0);
        } else {
            draw_symbol(1000 - i * 12, 20, font_Coin, 0, 50, 200);
        }
    }
}

// STRUKTURA STANU GRY (Nasza Kapsuła Czasu)
typedef struct {
    int magic_number; // Unikalna sygnatura, byśmy wiedzieli, że na dysku faktycznie jest nasza gra
    int osadnik_x;
    int osadnik_y;
    // W przyszłości wrzucisz tu: int zloto, int tura, tablice miast itp.
} GameState;

// Tworzymy globalną instancję gry. "volatile", bo pola zmienia przerwanie klawiatury.
volatile GameState state;

// Flagi dla naszej pętli głównej
volatile int action_save = 0;
volatile int action_load = 0;

// Skrzynka transportowa Magazyniera: dokładnie jeden sektor (256 słów = 512 bajtów).
// Dysk ZAWSZE przenosi pełne 512 bajtów, a nasza struktura jest dużo mniejsza,
// dlatego nigdy nie podajemy sterownikowi adresu samej struktury!
unsigned short sector_buffer[256];

// FUNKCJE SERIALIZACJI (Magazynier Pakowacz)
// Zwracają 1, gdy operacja się udała, 0 w razie porażki.
int save_game() {
    // Obliczamy, ile sektorów potrzebujemy (zaokrąglenie w górę do pełnych 512 bajtów)
    int sectors_needed = (sizeof(GameState) + 511) / 512;
    unsigned char* data_ptr = (unsigned char*)&state;
    int bytes_left = sizeof(GameState);

    // Zapisujemy kolejne sektory zaczynając od półki nr 100
    for (int i = 0; i < sectors_needed; i++) {
        unsigned char* box = (unsigned char*)sector_buffer;

        // Pakujemy do skrzynki kolejną porcję struktury, resztę wypełniamy zerami
        for (int j = 0; j < 512; j++) {
            box[j] = (bytes_left > 0) ? *data_ptr : 0;
            if (bytes_left > 0) { data_ptr++; bytes_left--; }
        }
        if (!ata_lba_write(100 + i, sector_buffer)) return 0;
    }
    return 1;
}

int load_game() {
    int sectors_needed = (sizeof(GameState) + 511) / 512;
    GameState loaded;                              // Tymczasowa kopia - najpierw sprawdzimy pieczęć!
    unsigned char* data_ptr = (unsigned char*)&loaded;
    int bytes_left = sizeof(GameState);

    // Czytamy po kolei z półek do skrzynki, a ze skrzynki wyjmujemy tylko tyle
    // bajtów, ile mieści nasza struktura (ani jednego więcej!)
    for (int i = 0; i < sectors_needed; i++) {
        if (!ata_lba_read(100 + i, sector_buffer)) return 0;
        unsigned char* box = (unsigned char*)sector_buffer;
        for (int j = 0; j < 512 && bytes_left > 0; j++) {
            *data_ptr = box[j];
            data_ptr++; bytes_left--;
        }
    }

    // Weryfikujemy, czy to, co wyciągnęliśmy z dysku, to na pewno nasza gra!
    if (loaded.magic_number != 0x415343) return 0;

    state.osadnik_x = loaded.osadnik_x;
    state.osadnik_y = loaded.osadnik_y;
    return 1;
}

// REAKCJA NA DZWONEK KLAWIATURY (IRQ1)
void keyboard_handler_c() {
    // Telegrafista dzwoni! Natychmiast wyciągamy karteczkę ze skrzynki 0x60.
    // Jeśli tego nie zrobimy, klawiatura się zablokuje.
    unsigned char scancode = port_byte_in(0x60);

    // Sprawdzamy, jaki klawisz został wciśnięty, i przesuwamy Osadnika o 10 pikseli.
    // Dodatkowe warunki pilnują, żeby Osadnik nie wypłynął poza ekran (1024x768) -
    // rysowanie poza pamięcią wideo nadpisałoby przypadkowy RAM!
    if (scancode == 0x48) {        // Strzałka w górę
        if (state.osadnik_y >= 10) state.osadnik_y -= 10;
    } else if (scancode == 0x50) { // Strzałka w dół
        if (state.osadnik_y <= 740) state.osadnik_y += 10;
    } else if (scancode == 0x4B) { // Strzałka w lewo
        if (state.osadnik_x >= 10) state.osadnik_x -= 10;
    } else if (scancode == 0x4D) { // Strzałka w prawo
        if (state.osadnik_x <= 1000) state.osadnik_x += 10;
    }
    // NOWOŚĆ: Scancode 0x30 to klawisz 'B' na klawiaturze (od Build)
    else if (scancode == 0x30) {
        action_build_city = 1;     // Podnosimy flagę rozkazu dla pętli głównej!
    }
    // NOWOŚĆ: Scancode 0x13 to klawisz 'R' (Rekrutuj)
    else if (scancode == 0x13) {
        action_recruit_unit = 1;
    }
    // --- NOWOŚĆ: Przyciski Magazyniera ---
    else if (scancode == 0x1F) {   // 'S' (Save)
        action_save = 1;
    } else if (scancode == 0x26) { // 'L' (Load)
        action_load = 1;
    }
    // NOWOŚĆ: Scancode 0x14 to klawisz 'T' (Trade - Handel)
    else if (scancode == 0x14) {
        action_trade = 1;
    }

    // Na koniec wysyłamy sygnał "Odebrano!" (EOI) do Recepcjonistki (PIC).
    port_byte_out(0x20, 0x20);
}

// ZMIENNE GLOBALNE DLA MYSZY
volatile int mouse_x = 512;         // Kursor startuje na środku ekranu (1024/2)
volatile int mouse_y = 384;         // (768/2)
unsigned char mouse_bytes[3]; // Tablica trzymająca nasze 3 strony telegramu
int mouse_cycle = 0;        // Licznik stron (od 0 do 2)

// Pomocnicza funkcja do czekania na gotowość portu klawiatury/myszy
void mouse_wait(unsigned char type) {
    int time_out = 100000;
    if (type == 0) {
        while (time_out--) { if ((port_byte_in(0x64) & 1) == 1) return; }
    } else {
        while (time_out--) { if ((port_byte_in(0x64) & 2) == 0) return; }
    }
}

// INICJALIZACJA HARDWARE'U MYSZY
// Ta funkcja wybudza mysz i prosi układ 8042 o kierowanie danych na IRQ12
void mouse_init() {
    unsigned char status;

    // A. Włącz Auxiliary Device (Mysz) w układzie
    mouse_wait(1);
    port_byte_out(0x64, 0xA8);

    // B. Powiedz układowi, by włączył przerwania dla myszy (IRQ12)
    mouse_wait(1);
    port_byte_out(0x64, 0x20); // Komenda "Czytaj stan"
    mouse_wait(0);
    status = port_byte_in(0x60);
    status |= 2;               // Ustawiamy drugi bit (włącza IRQ12)
    mouse_wait(1);
    port_byte_out(0x64, 0x60); // Komenda "Zapisz stan"
    mouse_wait(1);
    port_byte_out(0x60, status);

    // C. Wyślij komendę domyślnych ustawień bezpośrednio do myszy
    mouse_wait(1);
    port_byte_out(0x64, 0xD4); // D4 oznacza "Następny bajt idzie do myszy, nie do klawiatury"
    mouse_wait(1);
    port_byte_out(0x60, 0xF6); // F6 = Użyj ustawień domyślnych
    mouse_wait(0);
    port_byte_in(0x60);        // Zignoruj odpowiedź sprzętu (ACK)

    // D. Włącz strumieniowanie pakietów! Od teraz mysz zacznie dzwonić!
    mouse_wait(1);
    port_byte_out(0x64, 0xD4);
    mouse_wait(1);
    port_byte_out(0x60, 0xF4); // F4 = Włącz nadawanie
    mouse_wait(0);
    port_byte_in(0x60);        // Zignoruj ACK
}

// REAKCJA NA DZWONEK MYSZY (IRQ12 / IDT 44)
void mouse_handler_c() {
    unsigned char status = port_byte_in(0x64);
    
    // Upewniamy się, że to na pewno mysz wrzuciła list, a nie klawiatura
    if (status & 0x20) {
        // Czytamy bieżący fragment telegramu (bajt 0, 1 lub 2)
        mouse_bytes[mouse_cycle] = port_byte_in(0x60);

        // Synchronizacja: w PIERWSZYM bajcie pakietu bit nr 3 (wartość 8) jest zawsze
        // ustawiony. Jeśli go nie ma, to zgubiliśmy rytm - odrzucamy bajt i czekamy dalej.
        if (mouse_cycle == 0 && (mouse_bytes[0] & 0x08) == 0) {
            port_byte_out(0xA0, 0x20);
            port_byte_out(0x20, 0x20);
            return;
        }
        mouse_cycle++;

        // Gdy uzbieramy całą paczkę (3 strony), składamy wiadomość!
        if (mouse_cycle == 3) {
            mouse_cycle = 0; // Resetujemy licznik dla kolejnego ruchu

            // Pamiętaj: pierwsza strona (mouse_bytes[0]) ma bity znaków (+/-)
            // Strona druga [1] to oś X, strona trzecia [2] to oś Y
            
            // Magiczna matematyka wektorów przesunięcia (tzw. delta)
            // Bity 4 i 5 pierwszego bajtu to znaki (+/-) dla X i Y. Odejmując 256,
            // gdy bit znaku jest ustawiony, dostajemy liczbę ze znakiem z zakresu -256..255.
            int delta_x = mouse_bytes[1] - ((mouse_bytes[0] << 4) & 0x100);
            int delta_y = mouse_bytes[2] - ((mouse_bytes[0] << 3) & 0x100);

            mouse_x += delta_x;
            mouse_y -= delta_y; // Odwracamy oś Y (mysz liczy "w górę" inaczej niż monitor)

            // Limity brzegowe, żeby kursor nie wyleciał z Oceanu (1024x768)!
            if (mouse_x < 0) mouse_x = 0;
            if (mouse_x > 1016) mouse_x = 1016;
            if (mouse_y < 0) mouse_y = 0;
            if (mouse_y > 752) mouse_y = 752;
        }
    }

    // Niezwykle ważne: EOI (Sygnał potwierdzenia). Mysz jest na IRQ12, 
    // więc dzwoni przez układ Pomocniczy. Musimy uciszyć OBA układy (Slave i Master).
    port_byte_out(0xA0, 0x20); // Uciszenie Slave PIC
    port_byte_out(0x20, 0x20); // Uciszenie Master PIC
}

void main() {
    // --- Ekran: LFB, Ocean, Osadnik i Miasto (bez zmian względem rozdziału 3.2) ---
    unsigned int *lfb_pointer_address = (unsigned int *)0x5000;
    vram = (volatile unsigned char *)(*lfb_pointer_address);

    for (int y = 0; y < height; y++) {
        for (int x = 0; x < width; x++) {
            int offset = (y * width + x) * bytes_per_pixel;
            vram[offset]     = 200;  // Blue
            vram[offset + 1] = 50;   // Green
            vram[offset + 2] = 0;    // Red
        }
    }
    draw_symbol(500, 300, font_S, 255, 255, 0);
    draw_symbol(520, 300, font_City, 255, 255, 255);

    // --- REPROGRAMOWANIE PIC (RECEPCJONISTKI) ---
    port_byte_out(0x20, 0x11); // Inicjalizacja Master PIC
    port_byte_out(0xA0, 0x11); // Inicjalizacja Slave PIC
    port_byte_out(0x21, 0x20); // Remap Master PIC na przerwania od 32 (0x20)
    port_byte_out(0xA1, 0x28); // Remap Slave PIC na przerwania od 40 (0x28)
    port_byte_out(0x21, 0x04); // Kaskadowanie
    port_byte_out(0xA1, 0x02);
    port_byte_out(0x21, 0x01); // Tryb 8086
    port_byte_out(0xA1, 0x01);
    // Maska przerwań: bit = 1 oznacza "ten dzwonek jest WYCISZONY".
    // Na razie wyciszamy wszystkie 16 linii - nie mamy jeszcze dla nich żadnych
    // procedur w IDT. Będziemy je odblokowywać pojedynczo w kolejnych rozdziałach.
    port_byte_out(0x21, 0xFF); // Master: wszystkie linie IRQ0-7 wyciszone
    port_byte_out(0xA1, 0xFF); // Slave:  wszystkie linie IRQ8-15 wyciszone

    // --- BUDOWA KSIĄŻKI TELEFONICZNEJ (IDT) ---
    idt_reg.base = (unsigned int) &idt;
    idt_reg.limit = 256 * sizeof(struct idt_entry) - 1;

    // Przypisujemy nasz asemblerowy uchwyt "isr50" do przerwania nr 50
    set_idt_gate(50, (unsigned int)isr50);

    // Mówimy procesorowi: "Oto Twoja nowa książka procedur awaryjnych!"
    __asm__ volatile("lidt (%0)" : : "r" (&idt_reg));

    // --- SYGNALIZACJA TESTOWA ---
    __asm__ volatile("int $50");

    init_heap(); // Włączenie zarządcy sterty!

    // Przypinamy dzwonek zegarowy (Przerwanie 32) do Książki IDT
    set_idt_gate(32, (unsigned int)isr32);

    // NOWOŚĆ: Przypinamy dzwonek klawiatury (Przerwanie 33) do naszej Książki IDT!
    set_idt_gate(33, (unsigned int)isr33);

    // NOWOŚĆ: Przypinamy Dzwonek Myszy (Przerwanie 44) i inicjalizujemy hardware!
    set_idt_gate(44, (unsigned int)isr44);
    mouse_init(); // Wybudzamy sprzętowego gryzonia!

    // Włączamy zegar
    init_timer(100);

    // Odblokowujemy dzwonki u OBU Recepcjonistek:
    //  Master: 0xF8 = 11111000 -> IRQ0 (zegar), IRQ1 (klawiatura) i IRQ2 (łącznik do Slave!)
    //  Slave:  0xEF = 11101111 -> IRQ12 (mysz) to bit nr 4 w układzie pomocniczym (12 - 8 = 4)
    port_byte_out(0x21, 0xF8);
    port_byte_out(0xA1, 0xEF);

    // Odblokowujemy przerwania w procesorze
    __asm__ volatile("sti");

    ata_init(); // Sprawdzamy, czy dysk twardy w ogóle jest podłączony

    // Ustawienie początkowe naszego Osadnika po starcie systemu
    state.magic_number = 0x415343; // Magiczna liczba w Hex (litery "ASC")
    state.osadnik_x = 500;
    state.osadnik_y = 300;

    // NOWOŚĆ: Budzimy łączność ze światem!
    init_network();

    if (siec_gotowa) {
        // Włączamy Urząd Pocztowy! Jeśli karta nie odpowie, wyłączamy dyplomację.
        if (!pcnet_start()) siec_gotowa = 0;
    }

    if (siec_gotowa) {
        // Jeśli sprzęt się zameldował, wygenerujemy radosny sygnał powitalny!
        play_sound(600);
        sleep(5);
        play_sound(800);
        sleep(5);
        stop_sound();
    }

    // --- GŁÓWNA PĘTLA GRY (GAME LOOP) ---
    int osadnik_visible = 1;

    // Będziemy przechowywać "starą" pozycję myszy, by wiedzieć, gdzie ją zmazać (usunąć ducha)
    int stary_mouse_x = mouse_x;
    int stary_mouse_y = mouse_y;

    while(1) {

        // --- SPRAWDZANIE POCZTY PRZYCHODZĄCEJ (Polling) ---
        if (siec_gotowa) {
            // Jeśli karta oddała nam koszyk (zniknął bit OWN 0x80000000)...
            if ((rx_desc.status & 0x80000000) == 0) {
                struct EthernetFrame* rx_frame = (struct EthernetFrame*)rx_buffer;

                // Sprawdzamy czy to nasza elitarna gra (typ 0x1337) i czy w środku jest "GOLD"
                if (rx_frame->type == 0x3713 &&
                    rx_frame->payload[0] == 'G' && rx_frame->payload[1] == 'O' &&
                    rx_frame->payload[2] == 'L' && rx_frame->payload[3] == 'D') {
                    // SĄSIAD PRZYSŁAŁ ZŁOTO!
                    gold += 50;
                    play_sound(1500); // Triumfalny, piskliwy dźwięk!
                    sleep(15);
                    stop_sound();
                }

                // Oddajemy koszyk z powrotem karcie, by łapała kolejne pakiety
                rx_desc.msg_len = 0;
                rx_desc.status = pcnet_desc_status(RX_BUFFER_SIZE, 0);
            }
        }

        // --- OBSŁUGA WYSYŁANIA ---
        if (action_trade == 1) {
            if (siec_gotowa && gold >= 50) {
                send_trade_offer();
                play_sound(500); // Niski dźwięk wysłania gołębia
                sleep(10);
                stop_sound();
            }
            action_trade = 0;
        }

        // --- OBSŁUGA ZDARZEŃ W TLE ---
        if (action_build_city == 1) {
            // Narysuj miasto w obecnej pozycji naszego Osadnika!
            draw_symbol(state.osadnik_x, state.osadnik_y, font_City, 255, 255, 255);

            // Wydaj radosny, wysoki dźwięk (1000 Hz) sygnalizujący sukces!
            play_sound(1000);

            // Zatrzymaj główną pętlę na chwilę, aby dźwięk miał czas wybrzmieć (ok. 150 milisekund)
            sleep(15);

            // Natychmiast ucisz PC Speaker!
            stop_sound();

            // Opuść flagę (wykonaliśmy rozkaz)
            action_build_city = 0;
        }

        if (action_recruit_unit == 1) {
            // Rekrutujemy tylko raz - w tym rozdziale mamy jeden wskaźnik na jednego Wojownika.
            if (zrekrutowany_wojownik == 0) {
                // MAGICZNY MOMENT! Gra w locie rezerwuje pamięć na nową strukturę!
                zrekrutowany_wojownik = (Unit*) malloc(sizeof(Unit));

                // Ustawiamy parametry nowo narodzonego żołnierza (pojawia się obok miasta)
                zrekrutowany_wojownik->x = 540;
                zrekrutowany_wojownik->y = 300;
                zrekrutowany_wojownik->symbol_bitmap = font_S; // Dla testu użyjemy symbolu S
            }

            // Zagramy niższy dźwięk sukcesu (400 Hz) z okazji rekrutacji
            play_sound(400);
            sleep(10);
            stop_sound();

            action_recruit_unit = 0; // Wykonano
        }

        // Kapsuła Czasu!
        if (action_save == 1) {
            if (save_game()) {
                play_sound(800);  // Dźwięk powiadomienia o udanym zapisie
            } else {
                play_sound(150);  // Niskie buczenie: zapis się NIE udał (brak dysku?)
            }
            sleep(10);
            stop_sound();
            action_save = 0;
        }

        if (action_load == 1) {
            // Zanim wczytamy nową pozycję, zmazujemy Osadnika ze starego miejsca
            draw_symbol(state.osadnik_x, state.osadnik_y, font_S, 0, 50, 200);

            if (load_game()) {
                play_sound(1200); // Radosny, wysoki dźwięk wczytania!
            } else {
                play_sound(150);  // Na dysku nie ma naszego zapisu
            }
            sleep(10);
            stop_sound();
            action_load = 0;
        }

        // Rysujemy naszego zrekrutowanego wojownika (jeśli już istnieje)
        if (zrekrutowany_wojownik != 0) {
            draw_symbol(zrekrutowany_wojownik->x, zrekrutowany_wojownik->y,
                        zrekrutowany_wojownik->symbol_bitmap, 255, 100, 50); // Rysujemy na pomarańczowo!
        }

        // 1. Zmaż stare pozycje (pokryj je kolorem oceanu R=0, G=50, B=200)
        if (!osadnik_visible) {
            draw_symbol(state.osadnik_x, state.osadnik_y, font_S, 0, 50, 200);
        }
        draw_symbol(stary_mouse_x, stary_mouse_y, font_Cursor, 0, 50, 200); // Zmazanie starego kursora

        // 2. Narysuj miasto i migającego Osadnika (tak jak poprzednio)
        draw_symbol(520, 300, font_City, 255, 255, 255);

        // NOWOŚĆ: Jeśli karta sieciowa działa, postaw Wieżę Sygnałową (N) w lewym górnym rogu ekranu!
        if (siec_gotowa) {
            draw_symbol(20, 20, font_Network, 255, 0, 255); // Purpurowa antena dyplomacji
        }

        // NOWOŚĆ: Skarbiec Wodza w prawym górnym rogu (1 moneta = 50 sztuk złota)
        draw_gold();
        if (osadnik_visible) {
            draw_symbol(state.osadnik_x, state.osadnik_y, font_S, 255, 255, 0);
        }

        // 3. Narysuj MYSZKĘ na jej NOWEJ pozycji! (Rysujemy jaskrawozielonym kolorem)
        // Pozycję czytamy RAZ do zmiennych lokalnych - przerwanie może ją zmienić w każdej chwili,
        // a my musimy zapamiętać dokładnie to miejsce, w którym narysowaliśmy kursor.
        int mx = mouse_x;
        int my = mouse_y;
        draw_symbol(mx, my, font_Cursor, 0, 255, 0);

        // 4. Zaktualizuj stan dla kolejnego przebiegu pętli
        stary_mouse_x = mx;
        stary_mouse_y = my;
        osadnik_visible = !osadnik_visible;

        sleep(10); // Responsywna drzemka gry
    }
}
