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

// EKRAN I RYSOWANIE (PODWÓJNE BUFOROWANIE)
#define SCREEN_W 1024
#define SCREEN_H 768
#define BYTES_PER_PIXEL 3

volatile unsigned char *vram;       // Wskaźnik na prawdziwą kartę wideo (LFB)
unsigned char *backbuffer;          // Wskaźnik na nasz ukryty brudnopis zrobiony przez Malloc!
int screen_bytes = SCREEN_W * SCREEN_H * BYTES_PER_PIXEL;  // Rozmiar klatki w bajtach (ponad 2 MB)

// SYSTEM KOPIOWANIA PAMIĘCI (MEMCPY)
// Kopiuje n_bytes bajtów z 'source' do 'dest'. Rozkaz procesora "rep movsl" przenosi
// za jednym zamachem całe 32-bitowe słowa (4 bajty), a "rep movsb" dobiera resztę (0-3 bajty).
void memory_copy(unsigned char* source, unsigned char* dest, int n_bytes) {
    int words = n_bytes / 4;
    int rest  = n_bytes % 4;
    __asm__ volatile("cld; rep movsl" : "+S" (source), "+D" (dest), "+c" (words) : : "memory");
    __asm__ volatile("rep movsb"      : "+S" (source), "+D" (dest), "+c" (rest)  : : "memory");
}

// Funkcja rysująca - NIE tyka już vram, rysuje po ukrytym 'backbufferze'
void draw_symbol(int pos_x, int pos_y, unsigned char* bitmap, int r, int g, int b) {
    for (int row = 0; row < 16; row++) {
        unsigned char row_data = bitmap[row];
        for (int col = 0; col < 8; col++) {
            if (row_data & (128 >> col)) {
                int pixel_x = pos_x + col;
                int pixel_y = pos_y + row;

                // Zabezpieczenie: nie rysujemy poza brudnopisem
                if (pixel_x >= 0 && pixel_x < SCREEN_W && pixel_y >= 0 && pixel_y < SCREEN_H) {
                    int offset = (pixel_y * SCREEN_W + pixel_x) * BYTES_PER_PIXEL;
                    backbuffer[offset]     = b;
                    backbuffer[offset + 1] = g;
                    backbuffer[offset + 2] = r;
                }
            }
        }
    }
}

// Szybkie czyszczenie Backbuffera (malowanie na jednolity ocean)
void clear_backbuffer() {
    for (int i = 0; i < screen_bytes; i += 3) {
        backbuffer[i]     = 200; // B
        backbuffer[i + 1] = 50;  // G
        backbuffer[i + 2] = 0;   // R
    }
}

// Magiczna funkcja odsłaniająca kurtynę na sam koniec!
void swap_buffers() {
    memory_copy(backbuffer, (unsigned char*)vram, screen_bytes);
}

// TESTOWE PRZERWANIE NR 50
// Pamiątka z rozdziału 4.1. Zostawiamy pustą procedurę - przerwania już nie rysują po ekranie.
void isr50_handler_c() {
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

// DŹWIĘK W TLE: włącza ton i zapamiętuje, przy której kresce zegara trzeba go uciszyć.
// Pętla gry nie musi już zasypiać na czas dźwięku - woła tylko update_sound() co klatkę.
volatile int sound_active = 0;
unsigned int sound_stop_tick = 0;

void beep(unsigned int frequency, int ticks) {
    play_sound(frequency);
    sound_stop_tick = global_ticks + ticks;
    sound_active = 1;
}

void update_sound() {
    if (sound_active && global_ticks >= sound_stop_tick) {
        stop_sound();
        sound_active = 0;
    }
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

// REZERWACJA PAMIĘCI (Zmienne globalne dla Poczty)
#define RX_BUFFER_SIZE 1536       // Największa ramka Ethernet ma 1518 bajtów (z 4-bajtową sumą kontrolną) - bierzemy z zapasem

struct InitBlock pcnet_init_block;
volatile struct BufferDescriptor tx_desc; // Tylko jeden koszyk wysyłkowy dla prostoty
volatile struct BufferDescriptor rx_desc; // Tylko jeden koszyk odbiorczy
// Bufor odbiorczy MUSI pomieścić największą możliwą ramkę - karta wpisze do niego
// wszystko, co usłyszy na kablu, a nie tylko nasze małe paczki ze złotem!
unsigned char rx_buffer[RX_BUFFER_SIZE] __attribute__((aligned(16)));

volatile int gold = 100; // Skarbiec Wodza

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
    tx_desc.address = 0;     // Adres paczki wpiszemy tuż przed wysyłką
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

// =====================================================================
// MIĘDZYNARODOWA POCZTA (Koperty Ethernet -> IPv4 -> UDP -> Dane gry)
// =====================================================================

// ZŁOTE FUNKCJE SIECIOWE (Odwracanie bajtów dla Internetu)
// Odwraca 16-bitową liczbę (np. porty sieciowe)
unsigned short htons(unsigned short hostshort) {
    return (unsigned short)((hostshort >> 8) | (hostshort << 8));
}

// Odwraca 32-bitową liczbę (np. adresy IP)
unsigned int htonl(unsigned int hostlong) {
    return ((hostlong & 0x000000FF) << 24) |
           ((hostlong & 0x0000FF00) << 8) |
           ((hostlong & 0x00FF0000) >> 8) |
           ((hostlong & 0xFF000000) >> 24);
}

// Funkcja wyliczająca Sumę Kontrolną (Checksum) nagłówka IP - absolutnie wymagana przez internet!
// Zapobiega przetwarzaniu uszkodzonych pakietów.
unsigned short calculate_checksum(unsigned char *data, int nbytes) {
    unsigned int sum = 0;

    // Sumujemy wszystkie 16-bitowe słowa (bajt po bajcie, żeby nie martwić się o wyrównanie)
    while (nbytes > 1) {
        sum += (unsigned int)(data[0] | (data[1] << 8));
        data += 2;
        nbytes -= 2;
    }
    // Jeśli został 1 nieparzysty bajt
    if (nbytes == 1) {
        sum += data[0];
    }

    // Zawijamy nadmiar (przeniesienia ponad 16 bitów) i negujemy bity
    sum = (sum >> 16) + (sum & 0xFFFF);
    sum += (sum >> 16);
    return (unsigned short)~sum;
}

// STRUKTURY KOPERT INTERNETOWYCH (Bezwzględny format!)

// Koperta 1: KARTA SIECIOWA (MAC) - 14 bajtów
typedef struct {
    unsigned char dest_mac[6]; // Adres MAC rutera lub sąsiada
    unsigned char src_mac[6];  // Nasz MAC (wirtualnej maszyny)
    unsigned short ethertype;  // Typ: 0x0800 dla Internet Protocol (IPv4)
} __attribute__((packed)) EthernetHeader;

// Koperta 2: INTERNET (IPv4) - 20 bajtów
typedef struct {
    unsigned char version_ihl;     // Wersja IP (4) oraz długość nagłówka
    unsigned char tos;             // Typ usługi (zazwyczaj 0)
    unsigned short total_length;   // Długość całego pakietu (IP + UDP + Dane)
    unsigned short identification; // Unikalne ID pakietu
    unsigned short flags_frag;     // Flagi fragmentacji (np. 0x4000 = nie fragmentuj)
    unsigned char ttl;             // Time To Live (ile ruterów pakiet może minąć, np. 64)
    unsigned char protocol;        // Protokół ukryty w środku (17 = UDP)
    unsigned short checksum;       // Suma kontrolna tego nagłówka
    unsigned int src_ip;           // Nasz adres IP (np. 192.168.1.10)
    unsigned int dest_ip;          // Adres IP odbiorcy
} __attribute__((packed)) IPv4Header;

// Koperta 3: TRANSPORT (UDP) - 8 bajtów
typedef struct {
    unsigned short src_port;       // Nasz port wyjściowy (np. 12345)
    unsigned short dest_port;      // Port gry u sąsiada (np. 12345)
    unsigned short length;         // Długość: UDPHeader + Dane
    unsigned short checksum;       // Suma kontrolna UDP (0 = wyłączona, co IPv4 dopuszcza)
} __attribute__((packed)) UDPHeader;

// NASZA ZŁOTA PACZKA - Czyste dane gry! (12 bajtów)
typedef struct {
    char message[8];               // Np. "GOLD"
    int amount;                    // Np. 50 (Nasze złoto z ASCII Empire)
} __attribute__((packed)) GamePayload;

// STRUKTURA GŁÓWNA - Wielkie Pudło, które wręczamy karcie sieciowej.
// 14 + 20 + 8 + 12 = 54 bajty, a najkrótsza legalna ramka Ethernet ma 60 bajtów
// (bez 4-bajtowej sumy kontrolnej, którą dopisuje karta), dlatego dokładamy 6 bajtów wypełnienia.
typedef struct {
    EthernetHeader eth;
    IPv4Header ip;
    UDPHeader udp;
    GamePayload payload;
    unsigned char padding[6];
} __attribute__((packed)) FullNetworkPacket;

#define GAME_PORT 12345

// Nasz globalny bufor nadawczy (koszyk Tx z Rozdziału 9 wskazuje właśnie na niego)
FullNetworkPacket tx_packet;
unsigned short ip_packet_id = 1;   // Kolejny numer wysyłanego pakietu

// SILNIK WYSYŁAJĄCY PAKIETY W ŚWIAT
// Funkcja konstruująca i wystrzeliwująca pakiet przez kartę sieciową
void send_internet_trade_offer(unsigned int target_ip) {
    // Jeśli poprzedni gołąb jeszcze nie odleciał (koszyk wciąż należy do karty), rezygnujemy
    if (tx_desc.status & 0x80000000) return;

    // 1. Zdejmujemy złoto ze skarbca Wodza
    gold -= 50;

    // 2. Wypełniamy DANE GRY (Środek cebuli)
    for (int i = 0; i < 8; i++) tx_packet.payload.message[i] = 0;
    tx_packet.payload.message[0] = 'G';
    tx_packet.payload.message[1] = 'O';
    tx_packet.payload.message[2] = 'L';
    tx_packet.payload.message[3] = 'D';
    tx_packet.payload.amount = 50;
    for (int i = 0; i < 6; i++) tx_packet.padding[i] = 0;

    // 3. Wypełniamy nagłówek UDP (Warstwa Transportowa)
    tx_packet.udp.src_port = htons(GAME_PORT);  // Port naszej gry
    tx_packet.udp.dest_port = htons(GAME_PORT); // Port gry celu
    tx_packet.udp.length = htons(sizeof(UDPHeader) + sizeof(GamePayload));
    tx_packet.udp.checksum = 0;                 // 0 oznacza wyłączoną sumę kontrolną dla UDP

    // 4. Wypełniamy nagłówek IPv4 (Warstwa Internetu)
    // 0x45 to scalone dwie liczby: Wersja 4 (IPv4) i Długość Nagłówka 5 (5 * 32 bity = 20 bajtów)
    tx_packet.ip.version_ihl = 0x45;
    tx_packet.ip.tos = 0;
    tx_packet.ip.total_length = htons(sizeof(IPv4Header) + sizeof(UDPHeader) + sizeof(GamePayload));
    tx_packet.ip.identification = htons(ip_packet_id++);
    tx_packet.ip.flags_frag = htons(0x4000); // 0x4000 = Don't Fragment
    tx_packet.ip.ttl = 64;                   // Przeżyje maksymalnie 64 "przeskoki" ruterów
    tx_packet.ip.protocol = 17;              // Kod protokołu UDP

    // Adresy IP: nasz jest zakodowany na sztywno (192.168.1.10).
    // W hex to: 192=C0, 168=A8, 1=01, 10=0A -> 0xC0A8010A
    unsigned int my_ip = 0xC0A8010A;
    tx_packet.ip.src_ip = htonl(my_ip);
    tx_packet.ip.dest_ip = htonl(target_ip);

    // Zanim wyślemy, musimy wyliczyć sumę kontrolną samego nagłówka IP (wymóg ruterów!)
    tx_packet.ip.checksum = 0; // Zerujemy przed obliczeniem
    tx_packet.ip.checksum = calculate_checksum((unsigned char*)&tx_packet.ip, sizeof(IPv4Header));

    // 5. Wypełniamy nagłówek Ethernet (Warstwa Łącza)
    // Nie mamy protokołu ARP, więc nie znamy adresu MAC sąsiada - nadajemy do wszystkich (Broadcast)
    for (int i = 0; i < 6; i++) {
        tx_packet.eth.dest_mac[i] = 0xFF;
        tx_packet.eth.src_mac[i] = my_mac[i];      // Nasz własny adres MAC
    }
    // Wskazujemy warstwie Ethernetowej, że w środku znajduje się pakiet IPv4
    tx_packet.eth.ethertype = htons(0x0800);

    // 6. ODDANIE ZLECENIA KARCIE PCNET (Technologia DMA z Rozdziału 9)
    // Flagi: Własność karty (OWN) | Początek Pakietu (STP) | Koniec Pakietu (ENP) + rozmiar paczki
    tx_desc.address = (unsigned int)&tx_packet;
    tx_desc.status = pcnet_desc_status(sizeof(FullNetworkPacket), 0x03000000);

    // Uderzamy w dzwonek na Poczcie Głównej (bit TDMD), każąc karcie rozpocząć wysyłanie!
    pcnet_write_csr(0, 0x0008);
}

// ODBIÓR: czy w koszyku Rx leży paczka ze złotem dla naszej gry?
// Zwraca ilość złota z paczki albo 0, jeśli to nie nasz pakiet.
int receive_internet_trade_offer() {
    FullNetworkPacket* packet = (FullNetworkPacket*)rx_buffer;

    if (packet->eth.ethertype != htons(0x0800)) return 0;   // To nie IPv4
    if (packet->ip.version_ihl != 0x45) return 0;           // Nietypowy nagłówek IP
    if (packet->ip.protocol != 17) return 0;                // To nie UDP
    if (packet->udp.dest_port != htons(GAME_PORT)) return 0; // To nie port naszej gry
    if (packet->payload.message[0] != 'G' || packet->payload.message[1] != 'O' ||
        packet->payload.message[2] != 'L' || packet->payload.message[3] != 'D') return 0;

    // Nie ufamy ślepo danym z sieci: przyjmujemy tylko rozsądne kwoty
    if (packet->payload.amount <= 0 || packet->payload.amount > 1000) return 0;
    return packet->payload.amount;
}

// SKARBIEC NA EKRANIE
// Każda moneta w prawym górnym rogu to 50 sztuk złota (pokazujemy najwyżej 8 monet).
void draw_gold() {
    int coins = gold / 50;
    for (int i = 0; i < coins && i < 8; i++) {
        draw_symbol(1000 - i * 12, 20, font_Coin, 255, 215, 0);
    }
}

// STRUKTURA STANU GRY (Nasza Kapsuła Czasu)
typedef struct {
    int magic_number;   // Unikalna sygnatura, byśmy wiedzieli, że na dysku faktycznie jest nasza gra
    int osadnik_x;
    int osadnik_y;
    int miasto_x;       // Miasto założone przez gracza klawiszem 'B'
    int miasto_y;
    int miasto_aktywne; // 1 = miasto już istnieje
} GameState;

// Globalna instancja gry. Od teraz zmienia ją WYŁĄCZNIE pętla główna (przerwania jej nie dotykają).
GameState state;

// Skrzynka transportowa Magazyniera: dokładnie jeden sektor (256 słów = 512 bajtów).
unsigned short sector_buffer[256];

// =====================================================================
// KORPORACYJNY KATALOG (System plików FAT16)
// =====================================================================

// Kompletna struktura BIOS Parameter Block (Sektor 0 Dysku)
typedef struct {
    unsigned char jmp[3];               // Kod skoku dla maszyn x86
    char oem_id[8];                     // Nazwa narzędzia, które sformatowało dysk
    unsigned short bytes_per_sector;    // Domyślnie 512
    unsigned char sectors_per_cluster;  // Iloma sektorami zarządza jeden klaster
    unsigned short reserved_sectors;    // Ilość sektorów zarezerwowanych przed tablicą FAT
    unsigned char num_fats;             // Ilość tablic FAT (zazwyczaj 2)
    unsigned short root_dir_entries;    // Maksymalna ilość plików w głównym folderze (często 512)
    unsigned short total_sectors_short; // Ilość sektorów (dla małych dysków)
    unsigned char media_descriptor;     // Typ nośnika (np. 0xF8 dla twardego dysku)
    unsigned short fat_size_sectors;    // Ile sektorów ma jedna tablica FAT
    unsigned short sectors_per_track;   // Geometria
    unsigned short num_heads;           // Geometria głowic
    unsigned int hidden_sectors;        // Sektory ukryte przed partycją
    unsigned int total_sectors_long;    // Ilość sektorów (dla dużych dysków)

    // Specyficzne rozszerzenia systemu FAT16:
    unsigned char drive_number;         // Kod dysku używany w przerwaniach BIOS
    unsigned char reserved1;            // Nieużywane
    unsigned char boot_signature;       // Sygnatura rozszerzenia (0x29)
    unsigned int volume_id;             // Seryjny numer partycji
    char volume_label[11];              // Nazwa dysku (np. "ASCIIEMPIRE")
    char file_system_type[8];           // Tekst "FAT16   "
    // Od tego momentu zaczyna się surowy kod bootloadera
} __attribute__((packed)) FAT_BPB;

// Kompletny wpis w Głównym Folderze (Root Directory Entry - dokładnie 32 bajty!)
typedef struct {
    unsigned char name[8];        // Nazwa pliku: 8 znaków, dopełniona spacjami (bez kropki!)
    unsigned char ext[3];         // Rozszerzenie pliku: 3 znaki
    unsigned char attributes;     // Flagi (np. 0x20 oznacza zwykły plik archiwalny)
    unsigned char reserved[10];   // Zarezerwowane (m.in. dla Windows NT)
    unsigned short time;          // Czas modyfikacji pliku
    unsigned short date;          // Data modyfikacji pliku
    unsigned short start_cluster; // Numer pierwszego klastra z danymi (TUTAJ LEŻY NASZ SAVE!)
    unsigned int file_size;       // Dokładny rozmiar pliku w bajtach
} __attribute__((packed)) FAT_DirEntry;

// Zmienne operacyjne obliczone z BPB
int fat_gotowy = 0;                  // 1 = na dysku jest poprawny wolumin FAT16
unsigned int fat_start_sector;       // Pierwszy sektor pierwszej tablicy FAT
unsigned int fat_size_sectors;       // Rozmiar jednej tablicy FAT
unsigned int fat_count;              // Ile jest kopii tablicy FAT
unsigned int root_dir_start_sector;  // Pierwszy sektor Katalogu Głównego
unsigned int root_dir_sectors;       // Ile sektorów zajmuje Katalog Główny
unsigned int data_start_sector;      // Pierwszy sektor obszaru danych (klaster nr 2)
unsigned int sectors_per_cluster;

unsigned short dir_buffer[256];      // Skrzynka na jeden sektor katalogu
unsigned short fat_buffer[256];      // Skrzynka na jeden sektor tablicy FAT (256 wpisów po 16 bitów)

// Nazwa naszego pliku w formacie 8.3: "SAVE1   " + "SAV"
unsigned char save_name[11] = { 'S','A','V','E','1',' ',' ',' ', 'S','A','V' };

// Inicjacja, która uczy system czytać katalogi świata!
void init_fat16() {
    fat_gotowy = 0;

    // Z pomocą sterownika ATA z Rozdziału 8 pobieramy sektor zerowy
    if (!ata_lba_read(0, sector_buffer)) return;

    FAT_BPB* bpb = (FAT_BPB*)sector_buffer;
    unsigned char* raw = (unsigned char*)sector_buffer;

    // KONTROLA BEZPIECZEŃSTWA: zanim cokolwiek zapiszemy, upewniamy się, że to NAPRAWDĘ FAT16.
    // Na niesformatowanym dysku te pola to zera lub śmieci, a zapis według śmieciowej
    // matematyki zniszczyłby przypadkowe sektory!
    if (raw[510] != 0x55 || raw[511] != 0xAA) return;          // Brak pieczęci sektora rozruchowego
    if (bpb->bytes_per_sector != 512) return;
    if (bpb->sectors_per_cluster == 0 || bpb->num_fats == 0) return;
    if (bpb->fat_size_sectors == 0 || bpb->root_dir_entries == 0) return;
    if (bpb->file_system_type[0] != 'F' || bpb->file_system_type[1] != 'A' ||
        bpb->file_system_type[2] != 'T' || bpb->file_system_type[3] != '1' ||
        bpb->file_system_type[4] != '6') return;

    // Bezwzględna matematyka wyliczająca dokładne adresy obszarów na każdym znormalizowanym dysku!
    sectors_per_cluster = bpb->sectors_per_cluster;
    fat_start_sector = bpb->reserved_sectors;
    fat_size_sectors = bpb->fat_size_sectors;
    fat_count = bpb->num_fats;
    root_dir_start_sector = fat_start_sector + (fat_count * fat_size_sectors);

    // Wpis pliku to 32 bajty. Obliczamy ile sektorów zajmuje cały katalog główny (zaokrąglając w górę)
    root_dir_sectors = (bpb->root_dir_entries * 32 + 511) / 512;
    data_start_sector = root_dir_start_sector + root_dir_sectors;

    fat_gotowy = 1;
}

// Czy wpis katalogu nosi nazwę SAVE1.SAV?
int fat_is_save_entry(FAT_DirEntry* entry) {
    for (int i = 0; i < 8; i++) if (entry->name[i] != save_name[i]) return 0;
    for (int i = 0; i < 3; i++) if (entry->ext[i] != save_name[8 + i]) return 0;
    return 1;
}

// Przeszukuje Katalog Główny. Jeśli znajdzie SAVE1.SAV, zwraca 1.
// Jeśli pliku nie ma, ale jest wolne miejsce na nowy wpis, zwraca 2.
// W obu przypadkach wynik ląduje w (*sector, *index), a sektor katalogu zostaje w dir_buffer.
// Zwraca 0, gdy nie ma ani pliku, ani wolnego miejsca (albo dysk zawiódł).
int fat_find_save(unsigned int* sector, int* index) {
    int free_found = 0;
    unsigned int free_sector = 0;
    int free_index = 0;

    for (unsigned int s = 0; s < root_dir_sectors; s++) {
        if (!ata_lba_read(root_dir_start_sector + s, dir_buffer)) return 0;
        FAT_DirEntry* entries = (FAT_DirEntry*)dir_buffer;

        // 16 wpisów po 32 bajty = 512 bajtów sektora
        for (int i = 0; i < 16; i++) {
            unsigned char first = entries[i].name[0];

            // Znak 0x00 (nigdy nieużywany) lub 0xE5 (usunięty plik) oznacza wolne miejsce
            if (first == 0x00 || first == 0xE5) {
                if (!free_found) { free_found = 1; free_sector = root_dir_start_sector + s; free_index = i; }
                if (first == 0x00) goto koniec_szukania; // Za wpisem 0x00 nie ma już nic więcej
                continue;
            }
            if (fat_is_save_entry(&entries[i])) {
                *sector = root_dir_start_sector + s;
                *index = i;
                return 1;
            }
        }
    }

koniec_szukania:
    if (!free_found) return 0;
    if (!ata_lba_read(free_sector, dir_buffer)) return 0; // Wracamy do sektora z wolnym wpisem
    *sector = free_sector;
    *index = free_index;
    return 2;
}

// Szuka wolnego klastra (wpis 0x0000 w tablicy FAT) i od razu go rezerwuje, wpisując
// 0xFFFF ("ostatni klaster pliku") do WSZYSTKICH kopii tablicy FAT. Zwraca numer klastra lub 0.
// Dla prostoty przeglądamy tylko pierwszy sektor tablicy (klastry 2..255).
unsigned short fat_alloc_cluster() {
    if (!ata_lba_read(fat_start_sector, fat_buffer)) return 0;

    for (int cluster = 2; cluster < 256; cluster++) {
        if (fat_buffer[cluster] == 0x0000) {
            fat_buffer[cluster] = 0xFFFF;
            for (unsigned int copy = 0; copy < fat_count; copy++) {
                if (!ata_lba_write(fat_start_sector + copy * fat_size_sectors, fat_buffer)) return 0;
            }
            return (unsigned short)cluster;
        }
    }
    return 0; // Brak wolnych klastrów w pierwszym sektorze tablicy
}

// Zrzucanie gry do prawdziwego pliku SAVE1.SAV w systemie FAT16. Zwraca 1, gdy się udało.
int save_game_fat16(GameState* state_to_save) {
    if (!fat_gotowy) return 0;

    unsigned int dir_sector;
    int index;
    int result = fat_find_save(&dir_sector, &index);
    if (result == 0) return 0;

    FAT_DirEntry* entry = &((FAT_DirEntry*)dir_buffer)[index];

    if (result == 2) {
        // Pliku jeszcze nie ma: rezerwujemy klaster i wypełniamy nowy wpis w katalogu
        unsigned short cluster = fat_alloc_cluster();
        if (cluster == 0) return 0;

        // Format 8.3. Krótkie nazwy muszą być wyrównane spacjami!
        for (int i = 0; i < 8; i++) entry->name[i] = save_name[i];
        for (int i = 0; i < 3; i++) entry->ext[i] = save_name[8 + i];
        entry->attributes = 0x20; // Zwykły plik
        for (int i = 0; i < 10; i++) entry->reserved[i] = 0;
        entry->time = (12 << 11);                            // Godzina 12:00:00
        entry->date = ((2026 - 1980) << 9) | (1 << 5) | 1;   // Data 2026-01-01
        entry->start_cluster = cluster;
    }
    entry->file_size = sizeof(GameState);
    unsigned short cluster = entry->start_cluster;
    if (cluster < 2) return 0; // Uszkodzony wpis - nie ryzykujemy

    // Zapisujemy zmodyfikowany spis plików na dysk
    if (!ata_lba_write(dir_sector, dir_buffer)) return 0;

    // Pakujemy stan gry do skrzynki (reszta sektora to zera)...
    unsigned char* box = (unsigned char*)sector_buffer;
    unsigned char* src = (unsigned char*)state_to_save;
    for (int i = 0; i < 512; i++) box[i] = (i < (int)sizeof(GameState)) ? src[i] : 0;

    // ...i ostateczny krok: zrzucenie paczki na prawidłowy teren klastra w obszarze danych!
    // Klastry numeruje się od 2, stąd (cluster - 2).
    unsigned int target_sector = data_start_sector + (cluster - 2) * sectors_per_cluster;
    return ata_lba_write(target_sector, sector_buffer);
}

// Odczyt gry z pliku SAVE1.SAV. Zwraca 1, gdy plik istnieje i ma naszą pieczęć.
int load_game_fat16(GameState* state_to_load) {
    if (!fat_gotowy) return 0;

    unsigned int dir_sector;
    int index;
    if (fat_find_save(&dir_sector, &index) != 1) return 0; // Pliku nie ma

    FAT_DirEntry* entry = &((FAT_DirEntry*)dir_buffer)[index];
    if (entry->start_cluster < 2 || entry->file_size < sizeof(GameState)) return 0;

    unsigned int target_sector = data_start_sector + (entry->start_cluster - 2) * sectors_per_cluster;
    if (!ata_lba_read(target_sector, sector_buffer)) return 0;

    // Wyjmujemy ze skrzynki dokładnie tyle bajtów, ile ma struktura - do tymczasowej kopii
    GameState loaded;
    unsigned char* box = (unsigned char*)sector_buffer;
    unsigned char* dst = (unsigned char*)&loaded;
    for (int i = 0; i < (int)sizeof(GameState); i++) dst[i] = box[i];

    if (loaded.magic_number != 0x415343) return 0; // To nie nasza gra!
    *state_to_load = loaded;
    return 1;
}

// =====================================================================
// LĄD (Kontynent, po którym chodzą jednostki sterowane przez AI)
// =====================================================================
#define LAND_R 40
#define LAND_G 140
#define LAND_B 60

// Wypełnia prostokąt w Backbufferze jednolitym kolorem
void fill_rect(int x, int y, int w, int h, int r, int g, int b) {
    for (int py = y; py < y + h; py++) {
        for (int px = x; px < x + w; px++) {
            if (px >= 0 && px < SCREEN_W && py >= 0 && py < SCREEN_H) {
                int offset = (py * SCREEN_W + px) * BYTES_PER_PIXEL;
                backbuffer[offset]     = b;
                backbuffer[offset + 1] = g;
                backbuffer[offset + 2] = r;
            }
        }
    }
}

// Nasz kontynent ma kształt odwróconej litery "L": długi pas na północy
// i półwysep schodzący na południe. Między nimi leży zatoka (Ocean), którą trzeba obejść.
void draw_land() {
    fill_rect(60, 60, 660, 160, LAND_R, LAND_G, LAND_B);   // Pas północny:  x 60..719,  y 60..219
    fill_rect(460, 220, 260, 220, LAND_R, LAND_G, LAND_B); // Półwysep:      x 460..719, y 220..439
}

// =====================================================================
// SZTUCZNA INTELIGENCJA (Pełny Algorytm Szukania Ścieżki A*)
// =====================================================================

// Pełna struktura pojedynczego kafelka mapy dla AI
typedef struct AStarNode {
    int x;
    int y;
    int g_cost;               // Koszt od startu do tego punktu
    int h_cost;               // Przewidywany koszt do celu (Heurystyka)
    int f_cost;               // Całkowity koszt (g + h)
    struct AStarNode* parent; // Wskaźnik wstecz do odtworzenia pełnej ścieżki
    struct AStarNode* next;   // Wskaźnik do tworzenia listy łączonej (Open/Closed List)
} AStarNode;

// Oblicza odległość "Manhattan" (suma różnic w poziomie i w pionie, bez skosów)
int calculate_heuristic(int x1, int y1, int x2, int y2) {
    int dx = x1 > x2 ? x1 - x2 : x2 - x1;
    int dy = y1 > y2 ? y1 - y2 : y2 - y1;
    // UWAGA: mnożenie przez 10 zawyża szacunek dziesięciokrotnie (krok o 10 pikseli kosztuje 10, nie 100).
    // Algorytm mocno "ciągnie" przez to w stronę celu, ale nie gwarantuje drogi najkrótszej.
    return (dx + dy) * 10;
}

// Sprawdzenie kolizji na podstawie prawdziwego koloru terenu
int is_walkable(int x, int y) {
    if (x < 0 || x >= SCREEN_W || y < 0 || y >= SCREEN_H) return 0; // Krawędź ekranu to ściana

    // Sprawdzamy prawdziwy kolor w Backbufferze
    int offset = (y * SCREEN_W + x) * BYTES_PER_PIXEL;
    unsigned char b = backbuffer[offset];
    unsigned char g = backbuffer[offset + 1];
    unsigned char r = backbuffer[offset + 2];

    // Chodzić można wyłącznie po lądzie. Ocean (i wszystko inne) to przeszkoda.
    if (r == LAND_R && g == LAND_G && b == LAND_B) return 1;
    return 0;
}

// Silnik A*. Szuka drogi lądem ze startu do celu i zapisuje w (*next_x, *next_y)
// PIERWSZY krok tej drogi. Zwraca 1, gdy droga istnieje, 0 gdy cel jest nieosiągalny.
// UWAGA: wołamy go zaraz po draw_land(), zanim na brudnopisie pojawią się jednostki!
int find_path_astar(int start_x, int start_y, int target_x, int target_y, int* next_x, int* next_y) {
    AStarNode* open_list = 0;   // Węzły do sprawdzenia
    AStarNode* closed_list = 0; // Węzły już zbadane
    AStarNode* final_node = 0;  // Węzeł, w którym dotarliśmy do celu

    // Alokujemy początkowy punkt na Stercie
    AStarNode* start_node = (AStarNode*)malloc(sizeof(AStarNode));
    start_node->x = start_x;
    start_node->y = start_y;
    start_node->g_cost = 0;
    start_node->h_cost = calculate_heuristic(start_x, start_y, target_x, target_y);
    start_node->f_cost = start_node->g_cost + start_node->h_cost;
    start_node->parent = 0;
    start_node->next = 0;

    open_list = start_node;

    while (open_list != 0) {
        // Znajdujemy węzeł o najniższym koszcie f_cost na liście otwartej
        AStarNode* current = open_list;
        AStarNode* prev = 0;
        AStarNode* best = open_list;
        AStarNode* best_prev = 0;

        while (current != 0) {
            if (current->f_cost < best->f_cost) {
                best = current;
                best_prev = prev;
            }
            prev = current;
            current = current->next;
        }

        current = best;

        // Warunek sukcesu: jesteśmy o mniej niż jeden krok (10 pikseli) od celu
        if (calculate_heuristic(current->x, current->y, target_x, target_y) < 100) {
            final_node = current;
            break;
        }

        // Usuwamy z Open List
        if (best_prev != 0) {
            best_prev->next = current->next;
        } else {
            open_list = current->next;
        }

        // Dodajemy do Closed List
        current->next = closed_list;
        closed_list = current;

        // Badamy 4 kierunki sąsiadów (Góra, Dół, Lewo, Prawo) - skoki o 10 pikseli
        int dx[4] = {0, 0, -10, 10};
        int dy[4] = {-10, 10, 0, 0};

        for (int i = 0; i < 4; i++) {
            int new_x = current->x + dx[i];
            int new_y = current->y + dy[i];

            // Jeśli to Ocean, ignorujemy kierunek
            if (!is_walkable(new_x, new_y)) continue;

            // Sprawdzamy czy sąsiad nie jest już na liście zamkniętej
            int in_closed = 0;
            AStarNode* cl_node = closed_list;
            while (cl_node != 0) {
                if (cl_node->x == new_x && cl_node->y == new_y) {
                    in_closed = 1;
                    break;
                }
                cl_node = cl_node->next;
            }
            if (in_closed == 1) continue;

            // Sprawdzamy czy sąsiad jest już na liście otwartej
            int in_open = 0;
            AStarNode* op_node = open_list;
            while (op_node != 0) {
                if (op_node->x == new_x && op_node->y == new_y) {
                    in_open = 1;
                    // Jeśli znaleźliśmy lepszą drogę do tego samego węzła, aktualizujemy koszty
                    if (current->g_cost + 10 < op_node->g_cost) {
                        op_node->g_cost = current->g_cost + 10;
                        op_node->f_cost = op_node->g_cost + op_node->h_cost;
                        op_node->parent = current;
                    }
                    break;
                }
                op_node = op_node->next;
            }

            // Jeśli całkowicie nowy kafelek - dodajemy do kolejki sprawdzania
            if (in_open == 0) {
                AStarNode* neighbor = (AStarNode*)malloc(sizeof(AStarNode));
                neighbor->x = new_x;
                neighbor->y = new_y;
                neighbor->parent = current; // Bardzo ważne, pamięta skąd przyszedł!
                neighbor->g_cost = current->g_cost + 10;
                neighbor->h_cost = calculate_heuristic(new_x, new_y, target_x, target_y);
                neighbor->f_cost = neighbor->g_cost + neighbor->h_cost;
                neighbor->next = open_list;
                open_list = neighbor;
            }
        }
    }

    // Odtwarzanie ścieżki: cofamy się po wskaźnikach 'parent' od celu aż do węzła,
    // którego rodzicem jest start. To jest właśnie pierwszy krok, jaki należy wykonać.
    int found = 0;
    if (final_node != 0) {
        AStarNode* step = final_node;
        while (step->parent != 0 && step->parent->parent != 0) {
            step = step->parent;
        }
        *next_x = step->x;
        *next_y = step->y;
        found = 1;
    }

    // Sprzątanie po Geodecie: oddajemy pamięć WSZYSTKICH węzłów z obu list,
    // inaczej każde wywołanie zostawiałoby na stercie setki porzuconych działek (wyciek pamięci!)
    AStarNode* tmp;
    while (open_list != 0)   { tmp = open_list->next;   free(open_list);   open_list = tmp; }
    while (closed_list != 0) { tmp = closed_list->next; free(closed_list); closed_list = tmp; }

    return found;
}

// KOLEJKA ZDARZEŃ (EVENT QUEUE - KELNER)
#define MAX_EVENTS 256
volatile int event_queue[MAX_EVENTS];
volatile int eq_head = 0; // Tu przerwania dodają zdarzenia
volatile int eq_tail = 0; // Stąd Pętla Gry pobiera zdarzenia

// Kody zdarzeń (Nasze "zamówienia")
#define EV_MOVE_UP 1
#define EV_MOVE_DOWN 2
#define EV_MOVE_LEFT 3
#define EV_MOVE_RIGHT 4
#define EV_BUILD_CITY 5
#define EV_RECRUIT 6
#define EV_SAVE 7
#define EV_LOAD 8
#define EV_TRADE 9

// Funkcja, której Przerwania używają, by zostawić "karteczkę"
void push_event(int event_id) {
    int next = (eq_head + 1) % MAX_EVENTS;  // Po końcu tablicy wracamy na jej początek
    if (next == eq_tail) return;            // Szpikulec pełny - gubimy zamówienie zamiast psuć kolejkę
    event_queue[eq_head] = event_id;
    eq_head = next;
}

// Funkcja, której Pętla Gry używa, by czytać "karteczki"
int pop_event() {
    if (eq_head == eq_tail) return 0; // Brak zdarzeń do obsłużenia
    int event_id = event_queue[eq_tail];
    eq_tail = (eq_tail + 1) % MAX_EVENTS;
    return event_id;
}

// REAKCJA NA DZWONEK KLAWIATURY (IRQ1) - mniej krzyku, więcej porządku
void keyboard_handler_c() {
    unsigned char scancode = port_byte_in(0x60);

    // Zamiast ruszać zmiennymi gry, Przerwanie tylko zgłasza Zdarzenie do Kelnera!
    if (scancode == 0x48) push_event(EV_MOVE_UP);
    else if (scancode == 0x50) push_event(EV_MOVE_DOWN);
    else if (scancode == 0x4B) push_event(EV_MOVE_LEFT);
    else if (scancode == 0x4D) push_event(EV_MOVE_RIGHT);
    else if (scancode == 0x30) push_event(EV_BUILD_CITY); // B
    else if (scancode == 0x13) push_event(EV_RECRUIT);    // R
    else if (scancode == 0x1F) push_event(EV_SAVE);       // S
    else if (scancode == 0x26) push_event(EV_LOAD);       // L
    else if (scancode == 0x14) push_event(EV_TRADE);      // T

    port_byte_out(0x20, 0x20); // EOI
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

// Współrzędne Stolicy i punktu startowego Barbarzyńcy (oba leżą na lądzie)
#define CAPITAL_X 520
#define CAPITAL_Y 300
#define ENEMY_START_X 100
#define ENEMY_START_Y 100

// =====================================================================
// SERCE IMPERIUM (Main - Pętla Główna Gry)
// =====================================================================
void main() {
    // 1. Zlokalizuj prawdziwy VRAM
    unsigned int *lfb_pointer_address = (unsigned int *)0x5000;
    vram = (volatile unsigned char *)(*lfb_pointer_address);

    // 2. Sterta i Backbuffer: alokujemy wielki, ponad 2-megabajtowy blok RAM na nasz brudnopis!
    init_heap();
    backbuffer = (unsigned char*)malloc(screen_bytes);

    // 3. Recepcjonistka (PIC): przesunięcie numerów i wyciszenie wszystkich linii
    port_byte_out(0x20, 0x11); port_byte_out(0xA0, 0x11);
    port_byte_out(0x21, 0x20); port_byte_out(0xA1, 0x28);
    port_byte_out(0x21, 0x04); port_byte_out(0xA1, 0x02);
    port_byte_out(0x21, 0x01); port_byte_out(0xA1, 0x01);
    port_byte_out(0x21, 0xFF); port_byte_out(0xA1, 0xFF);

    // 4. Książka Procedur (IDT)
    idt_reg.base = (unsigned int) &idt;
    idt_reg.limit = 256 * sizeof(struct idt_entry) - 1;
    set_idt_gate(32, (unsigned int)isr32); // Zegar
    set_idt_gate(33, (unsigned int)isr33); // Klawiatura
    set_idt_gate(44, (unsigned int)isr44); // Mysz
    set_idt_gate(50, (unsigned int)isr50); // Dzwonek testowy
    __asm__ volatile("lidt (%0)" : : "r" (&idt_reg));

    // 5. Sprzęt: mysz, zegar, odblokowanie linii IRQ0, IRQ1, IRQ2 (kaskada) oraz IRQ12
    mouse_init();
    init_timer(100);
    port_byte_out(0x21, 0xF8);
    port_byte_out(0xA1, 0xEF);
    __asm__ volatile("sti");

    // 6. Dysk i sieć
    ata_init();
    init_fat16();      // Czy dysk jest sformatowany jako FAT16?
    init_network();
    if (siec_gotowa) {
        if (!pcnet_start()) siec_gotowa = 0;
    }
    if (siec_gotowa) {
        play_sound(600); sleep(5);
        play_sound(800); sleep(5);
        stop_sound();
    }

    // 7. Ustawienia startowe gry
    state.magic_number = 0x415343; // Magiczna pieczęć "ASC"
    state.osadnik_x = 500;
    state.osadnik_y = 300;
    state.miasto_aktywne = 0;      // Gracz nie założył jeszcze własnego miasta

    int osadnik_visible = 1;
    unsigned int last_blink_tick = global_ticks;

    // Barbarzyńca kontrolowany przez AI (zaczyna na północno-zachodnim krańcu kontynentu)
    int enemy_x = ENEMY_START_X;
    int enemy_y = ENEMY_START_Y;
    unsigned int last_enemy_tick = global_ticks;

    // MAGIA HARMONII ROZPOCZYNA SIĘ TUTAJ
    while(1) {

        // --- FAZA 1: PRZETWARZANIE LOGIKI I ZDARZEŃ ---
        int event = pop_event(); // Ściągamy karteczkę od Kelnera
        while (event != 0) {
            if (event == EV_MOVE_UP    && state.osadnik_y >= 10)   state.osadnik_y -= 10;
            if (event == EV_MOVE_DOWN  && state.osadnik_y <= 740)  state.osadnik_y += 10;
            if (event == EV_MOVE_LEFT  && state.osadnik_x >= 10)   state.osadnik_x -= 10;
            if (event == EV_MOVE_RIGHT && state.osadnik_x <= 1000) state.osadnik_x += 10;

            if (event == EV_BUILD_CITY) {
                // Nowe miasto powstaje tam, gdzie stoi Osadnik
                state.miasto_x = state.osadnik_x;
                state.miasto_y = state.osadnik_y;
                state.miasto_aktywne = 1;
                beep(1000, 15);
            }
            if (event == EV_RECRUIT) {
                if (zrekrutowany_wojownik == 0) {
                    zrekrutowany_wojownik = (Unit*) malloc(sizeof(Unit));
                    zrekrutowany_wojownik->x = 540;
                    zrekrutowany_wojownik->y = 300;
                    zrekrutowany_wojownik->symbol_bitmap = font_S;
                }
                beep(400, 10);
            }
            if (event == EV_SAVE) {
                if (save_game_fat16(&state)) beep(800, 10); else beep(150, 10);
            }
            if (event == EV_LOAD) {
                if (load_game_fat16(&state)) beep(1200, 10); else beep(150, 10);
            }
            if (event == EV_TRADE && siec_gotowa && gold >= 50) {
                // Wysyłamy złoto w kopercie UDP/IP na adres rozgłoszeniowy 255.255.255.255
                send_internet_trade_offer(0xFFFFFFFF);
                beep(500, 10);
            }

            event = pop_event(); // Bierzemy następną karteczkę, dopóki są
        }

        // Poczta przychodząca (Polling koszyka Rx)
        if (siec_gotowa && (rx_desc.status & 0x80000000) == 0) {
            int received_gold = receive_internet_trade_offer();
            if (received_gold > 0) {
                gold += received_gold;   // SĄSIAD PRZYSŁAŁ ZŁOTO!
                beep(1500, 15);
            }
            rx_desc.msg_len = 0;
            rx_desc.status = pcnet_desc_status(RX_BUFFER_SIZE, 0);
        }

        // Obsługa czasu: uciszanie dźwięku i animacja migania (co pół sekundy = 50 kresek zegara)
        update_sound();
        if (global_ticks - last_blink_tick >= 50) {
            osadnik_visible = !osadnik_visible;
            last_blink_tick = global_ticks;
        }

        // --- FAZA 2: RYSOWANIE W UKRYCIU (ZA KURTYNĄ) ---
        // Krok A: Zawsze najpierw wyczyść cały ukryty brudnopis (Namaluj czysty Ocean)...
        clear_backbuffer();

        // ...a na nim kontynent
        draw_land();

        // SZTUCZNA INTELIGENCJA: co pół sekundy (50 kresek zegara) Barbarzyńca robi jeden krok
        // w stronę Stolicy. A* uruchamiamy właśnie TERAZ: na brudnopisie jest sam teren
        // (ocean + ląd), więc badanie kolorów pikseli nie pomyli jednostek z przeszkodami.
        if (global_ticks - last_enemy_tick >= 50) {
            last_enemy_tick = global_ticks;

            if (calculate_heuristic(enemy_x, enemy_y, CAPITAL_X, CAPITAL_Y) < 100) {
                // Barbarzyńca dobił do bram Stolicy! Ostrzegawczy pomruk i powrót na start.
                beep(200, 30);
                enemy_x = ENEMY_START_X;
                enemy_y = ENEMY_START_Y;
            } else {
                int next_x, next_y;
                if (find_path_astar(enemy_x, enemy_y, CAPITAL_X, CAPITAL_Y, &next_x, &next_y)) {
                    enemy_x = next_x;
                    enemy_y = next_y;
                }
            }
        }

        // Krok B: Narysuj obiekty na Oceanie w brudnopisie
        draw_symbol(CAPITAL_X, CAPITAL_Y, font_City, 255, 255, 255); // Stolica

        if (state.miasto_aktywne) { // Miasto założone przez gracza
            draw_symbol(state.miasto_x, state.miasto_y, font_City, 255, 255, 255);
        }

        if (zrekrutowany_wojownik != 0) { // Pomarańczowy Wojownik ze sterty
            draw_symbol(zrekrutowany_wojownik->x, zrekrutowany_wojownik->y,
                        zrekrutowany_wojownik->symbol_bitmap, 255, 100, 50);
        }

        if (osadnik_visible) { // Migający Osadnik w aktualnej pozycji
            draw_symbol(state.osadnik_x, state.osadnik_y, font_S, 255, 255, 0);
        }

        // Rysujemy krwiożercze AI na czerwono!
        draw_symbol(enemy_x, enemy_y, font_Enemy, 255, 0, 0);

        if (siec_gotowa) { // Ikona sieci
            draw_symbol(20, 20, font_Network, 255, 0, 255);
        }

        draw_gold(); // Skarbiec

        // Zawsze rysuj Mysz NA SAMEJ GÓRZE wszystkiego
        draw_symbol(mouse_x, mouse_y, font_Cursor, 0, 255, 0);

        // --- FAZA 3: PODNIESIENIE KURTYNY ---
        // Wszystko narysowane na brudnopisie? Skopiuj to naraz na monitor!
        swap_buffers();

        // Krótka drzemka: czekamy na następne tyknięcie zegara (najwyżej 100 klatek na sekundę)
        sleep(1);
    }
}
