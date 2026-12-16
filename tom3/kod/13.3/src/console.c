// --- PLIK: src/console.c ---
// Tablica Ogłoszeń: dziennik jądra na ekranie (od pierwszych chwil startu) i w pamięci.
//
// Trzy zadania w jednym pliku:
//   1. HISTORIA   - każdy tekst od kprintf trafia do bufora w pamięci (pierścień 64 KB),
//   2. WCZESNY EKRAN - bufor ramki odwzorowany w tymczasowych tablicach stron, zanim powstaną docelowe,
//   3. RYSOWANIE  - litery 8x16 stawiane wprost w pamięci karty, bez brudnopisu i bez sterty.
//
// Zasada naczelna: ten kod musi działać, kiedy NIC innego jeszcze nie działa. Nie wolno mu
// przydzielać pamięci, czekać na przerwania ani wołać czegokolwiek, co samo pisze do dziennika.

#include "console.h"
#include "kprintf.h"
#include "screen.h"
#include "text.h"
#include "vmm.h"
#include "io.h"

// =====================================================================
// 1. HISTORIA
// Pierścień bajtów: nowe wypierają najstarsze. Obok - spis początków linii, żeby okno
// "Dziennik" mogło powiedzieć "daj mi 17. linię od końca" bez przeszukiwania wszystkiego.
// Pozycje liczymy "od początku świata" (bez zawijania); miejsce w pierścieniu to pozycja % rozmiar.
// =====================================================================
#define LOG_BYTES 65536
#define LOG_LINES 2048

static char log_ring[LOG_BYTES];
static unsigned int log_written = 0;                // Ile bajtów zapisano od startu
static unsigned int line_start[LOG_LINES];          // Pozycje początków kolejnych linii
static unsigned int line_total = 0;                 // Ile linii zaczęto od startu
static int at_line_start = 1;

static void history_add(char c) {
    if (at_line_start) {
        line_start[line_total % LOG_LINES] = log_written;
        line_total++;
        at_line_start = 0;
    }
    log_ring[log_written % LOG_BYTES] = c;
    log_written++;
    if (c == '\n') at_line_start = 1;
}

// Dostęp do dziennika jako ciągu bajtów (rozdział 13.2): ile zapisano od startu i kopia fragmentu.
// Zwraca liczbę skopiowanych bajtów albo -1, jeśli początek fragmentu został już nadpisany w kole.
unsigned int console_bytes_written() { return log_written; }

int console_copy(unsigned int position, char* out, int size) {
    unsigned int end = log_written;
    if (end - position > LOG_BYTES) return -1;
    int n = 0;
    while (n < size && position < end) out[n++] = log_ring[position++ % LOG_BYTES];
    return n;
}

unsigned int console_line_count() {
    unsigned int count = line_total;
    if (count > 0 && !at_line_start) count--;       // Ostatnia linia jeszcze niedokończona - nie pokazujemy jej
    return count > LOG_LINES - 1 ? LOG_LINES - 1 : count;
}

int console_get_line(unsigned int age, char* out, int size) {
    unsigned int complete = line_total - (at_line_start ? 0 : 1);
    if (age >= complete || age >= LOG_LINES - 1) return -1;
    unsigned int position = line_start[(complete - 1 - age) % LOG_LINES];
    if (log_written - position > LOG_BYTES) return -1;      // Początek tej linii został już nadpisany
    int n = 0;
    while (n < size - 1 && position < log_written) {
        char c = log_ring[position % LOG_BYTES];
        if (c == '\n') break;
        out[n++] = c;
        position++;
    }
    out[n] = 0;
    return n;
}

// =====================================================================
// 2. WCZESNY EKRAN
// Tymczasowe tablice stron z kernel_entry.asm pokazują tylko pierwszy gigabajt pamięci RAM,
// a bufor ramki leży gdzie indziej (w QEMU pod 2 GB, 3 GB albo 3,9 GB; na prawdziwych komputerach bywa i powyżej
// 4 GB). Dokładamy więc do NICH jedno odwzorowanie: dwie tablice (PDPT i PD) zapisane na stałe
// w jądrze - o ramki nie ma jeszcze kogo prosić - i duże strony po 2 MB.
// Adres wirtualny jest ten sam, pod którym vmm_init() pokaże bufor ramki w tablicach docelowych,
// więc po przesiadce na nowe tablice nic się dla nas nie zmienia.
// =====================================================================
static u64 early_pdpt[512] __attribute__((aligned(4096)));
static u64 early_pd[512] __attribute__((aligned(4096)));

#define HUGE_PAGE_BYTES 0x200000ul

static volatile unsigned char* early_map_framebuffer(uptr physical, unsigned int bytes) {
    if (physical & (HUGE_PAGE_BYTES - 1)) return 0;         // Dużą stroną nie trafimy w adres co do bajta
    uptr pages = (bytes + HUGE_PAGE_BYTES - 1) / HUGE_PAGE_BYTES;
    if (pages > 512) return 0;                              // Jedna tablica PD to najwyżej 1 GB

    for (uptr i = 0; i < pages; i++)
        early_pd[i] = (physical + i * HUGE_PAGE_BYTES) | PAGE_PRESENT | PAGE_WRITABLE | PAGE_HUGE;
    early_pdpt[0] = V2P(early_pd) | PAGE_PRESENT | PAGE_WRITABLE;

    // Tablica najwyższego poziomu, której procesor używa W TEJ CHWILI: jej adres fizyczny jest w CR3
    uptr cr3;
    __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
    u64* pml4 = (u64*)P2V(cr3 & PAGE_ADDRESS_MASK);
    pml4[PML4_INDEX(FRAMEBUFFER_BASE)] = V2P(early_pdpt) | PAGE_PRESENT | PAGE_WRITABLE;
    return (volatile unsigned char*)FRAMEBUFFER_BASE;
}

// =====================================================================
// 3. RYSOWANIE
// Ekran dzielimy na kratki: litera 8x16 pikseli, na dużych ekranach powiększona dwukrotnie.
// Treść kratek pamiętamy w tablicy 'cells' - dzięki temu przewijanie nie musi CZYTAĆ pamięci
// karty (to bywa bardzo wolne), tylko rysuje wszystko od nowa z naszej kopii.
// Przewijamy skokami po pół ekranu: mniej rysowania, a tekst zostaje w naturalnej kolejności.
// =====================================================================
#define MAX_COLUMNS 256
#define MAX_ROWS    96

typedef struct { unsigned char glyph, color; } Cell;

static volatile unsigned char* fb = 0;
static int active = 0;
static int columns, rows, scale;
static int cursor_column, cursor_row;
static Cell cells[MAX_ROWS][MAX_COLUMNS];
static int slow_mode = 0;

// Barwy: 0 = zwykły tekst, 1 = ostrzeżenie (linie ze słowem BŁĄD albo z ekranu awarii)
static unsigned int card_background, card_color[2];

// Kolor w formacie karty (te same przeliczenia co w screen.c, ale tam funkcja jest prywatna
// i pracuje na brudnopisie, którego jeszcze nie ma)
static unsigned int card_pixel(int r, int g, int b) {
    return (((unsigned int)r >> (8 - screen.red_size)) << screen.red_position) |
           (((unsigned int)g >> (8 - screen.green_size)) << screen.green_position) |
           (((unsigned int)b >> (8 - screen.blue_size)) << screen.blue_position);
}

// Rysuje poziomy odcinek jednego koloru: od (x, y), długości 'count' pikseli
static void span(int x, int y, int count, unsigned int pixel) {
    volatile unsigned char* p = fb + (uptr)y * (uptr)screen.pitch + (uptr)x * (uptr)screen.bytes_per_pixel;
    if (screen.bytes_per_pixel == 4) {
        volatile unsigned int* q = (volatile unsigned int*)p;
        for (int i = 0; i < count; i++) q[i] = pixel;
    } else if (screen.bytes_per_pixel == 3) {
        for (int i = 0; i < count; i++) {
            p[i * 3] = (unsigned char)pixel;
            p[i * 3 + 1] = (unsigned char)(pixel >> 8);
            p[i * 3 + 2] = (unsigned char)(pixel >> 16);
        }
    } else {
        volatile unsigned short* q = (volatile unsigned short*)p;
        for (int i = 0; i < count; i++) q[i] = (unsigned short)pixel;
    }
}

static void draw_cell(int column, int row) {
    Cell cell = cells[row][column];
    const unsigned char* glyph = font8x16[cell.glyph];
    unsigned int ink = card_color[cell.color];
    int x0 = column * 8 * scale, y0 = row * 16 * scale;
    for (int line = 0; line < 16; line++) {
        unsigned char bits = glyph[line];
        for (int repeat = 0; repeat < scale; repeat++) {
            int y = y0 + line * scale + repeat;
            for (int bit = 0; bit < 8; bit++)
                span(x0 + bit * scale, y, scale, (bits & (0x80 >> bit)) ? ink : card_background);
        }
    }
}

static void redraw_all() {
    for (int y = 0; y < screen.full_height; y++) span(0, y, screen.full_width, card_background);
    for (int row = 0; row < rows; row++)
        for (int column = 0; column < columns; column++)
            if (cells[row][column].glyph != 0) draw_cell(column, row);
}

// Koniec ekranu: górna połowa znika, dolna wędruje na jej miejsce
static void scroll_half() {
    int shift = rows / 2;
    for (int row = 0; row < rows; row++)
        for (int column = 0; column < columns; column++) {
            if (row + shift < rows) cells[row][column] = cells[row + shift][column];
            else { cells[row][column].glyph = 0; cells[row][column].color = 0; }
        }
    cursor_row -= shift;
    redraw_all();
}

// Opóźnienie bez zegara (zegara jeszcze nie ma): odczyt portu 0x80 trwa na prawdziwym sprzęcie
// około mikrosekundy. To port diagnostyczny - nic pod nim nie mieszka. W emulatorze trwa krócej.
static void rough_delay_ms(unsigned int ms) {
    for (unsigned int i = 0; i < ms * 1000; i++) port_byte_in(0x80);
}

static void new_line() {
    cursor_column = 0;
    cursor_row++;
    if (cursor_row >= rows) scroll_half();
    if (slow_mode) rough_delay_ms(100);
}

// Numer obrazka w czcionce wbudowanej: znaki ASCII 32-126, po nich 18 polskich liter
static unsigned char glyph_for(unsigned int code) {
    if (code >= 32 && code <= 126) return (unsigned char)(code - 32);
    for (int i = 0; i < FONT_POLISH; i++)
        if (font_polish_codes[i] == code) return (unsigned char)(FONT_ASCII + i);
    return '?' - 32;
}

static int has_word(const char* text, const char* word) {
    for (; *text != 0; text++) {
        const char* a = text;
        const char* b = word;
        while (*b != 0 && *a == *b) { a++; b++; }
        if (*b == 0) return 1;
    }
    return 0;
}

static void screen_write(const char* text) {
    unsigned char color = (has_word(text, "BŁĄD") || has_word(text, "KRONIKI KLĘSKI") || has_word(text, "zatrzymany")) ? 1 : 0;
    const unsigned char* p = (const unsigned char*)text;
    while (*p != 0) {
        unsigned int code = utf8_decode(&p);
        if (code == '\n') { new_line(); continue; }
        if (code == '\r') continue;
        if (cursor_column >= columns) new_line();           // Za długa linia: ciąg dalszy w następnej
        cells[cursor_row][cursor_column].glyph = glyph_for(code);
        cells[cursor_row][cursor_column].color = color;
        draw_cell(cursor_column, cursor_row);
        cursor_column++;
    }
}

// =====================================================================
// Wejścia z zewnątrz
// =====================================================================
void console_write(const char* text) {
    for (const char* p = text; *p != 0; p++) history_add(*p);
    if (active) screen_write(text);
}

// Dzieli ekran na kratki, czyści go i wypisuje wszystko, co do tej pory trafiło do historii
static void start_screen() {
    // Tablica korzysta z CAŁEGO ekranu karty, także wtedy, gdy gra dostanie tylko jego środek
    scale = screen.full_height >= 1400 ? 2 : 1;     // Na bardzo gęstych ekranach litery 16x32
    columns = screen.full_width / (8 * scale);
    rows = screen.full_height / (16 * scale);
    if (columns > MAX_COLUMNS) columns = MAX_COLUMNS;
    if (rows > MAX_ROWS) rows = MAX_ROWS;
    card_background = card_pixel(8, 12, 32);
    card_color[0] = card_pixel(215, 220, 225);
    card_color[1] = card_pixel(255, 200, 60);
    cursor_column = cursor_row = 0;
    for (int row = 0; row < rows; row++)
        for (int column = 0; column < columns; column++) { cells[row][column].glyph = 0; cells[row][column].color = 0; }
    redraw_all();                                   // Czyści cały ekran - także resztki obrazu firmware
    active = 1;

    char line[256];
    for (unsigned int age = console_line_count(); age > 0; age--) {
        if (console_get_line(age - 1, line, sizeof(line)) < 0) continue;
        screen_write(line);
        new_line();
    }
}

void console_early_init(const BootInfo* info, int slow) {
    slow_mode = slow;
    fb = early_map_framebuffer(info->framebuffer, screen.framebuffer_bytes);
    if (fb != 0) {
        start_screen();
        kprintf("Tablica Ogłoszeń: dziennik na ekranie, %d x %d znaków po %dx%d pikseli%s\n",
                columns, rows, 8 * scale, 16 * scale, slow ? "; POWOLI: 0,1 s na linię" : "");
    } else {
        // Trudno: ekran ruszy po vmm_init() - patrz console_set_framebuffer()
        kprintf("Tablica Ogłoszeń: bufor ramki pod adresem %p nie zaczyna się na granicy 2 MB - ekran ruszy po zbudowaniu tablic stron\n",
                (void*)info->framebuffer);
    }
}

void console_set_framebuffer(volatile unsigned char* framebuffer) {
    int late = (fb == 0);
    fb = framebuffer;
    if (late && fb != 0) {
        start_screen();             // Wypisze też wszystko, co do tej pory trafiło tylko do historii
        kprintf("Tablica Ogłoszeń: dziennik na ekranie od tej linii, %d x %d znaków\n", columns, rows);
    }
}

void console_stop() {
    if (!active) return;
    if (slow_mode) rough_delay_ms(10000);
    active = 0;
    // Gra zajmie tylko środek ekranu? Wokół zostałyby strzępy dziennika - zamalowujemy wszystko na czarno.
    if (screen.width != screen.full_width || screen.height != screen.full_height) {
        unsigned int black = card_pixel(0, 0, 0);
        for (int y = 0; y < screen.full_height; y++) span(0, y, screen.full_width, black);
    }
}

int console_active() { return active; }
