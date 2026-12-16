// --- PLIK: src/screen.c ---
// Płótno: podwójne buforowanie, rysowanie i zamiana pikseli na format karty graficznej.
//
// Do tej pory zakładaliśmy na sztywno 1024x768 i trzy bajty na piksel w kolejności B, G, R.
// Prawdziwe karty bywają różne: 32 bity na piksel, 16 bitów, linie dłuższe niż szerokość ekranu...
// Rozdzielamy więc dwie sprawy:
//   BRUDNOPIS ma zawsze ten sam, wygodny format (32 bity, 0x00RRGGBB) - cała gra rysuje tylko po nim;
//   KARTA ma format, jaki ma - i jedno jedyne miejsce (swap_buffers) wie, jak na niego przełożyć.

#include "kprintf.h"
#include "timer.h"
#include "hpet.h"
#include "screen.h"

ScreenMode screen;
int screen_width = 0, screen_height = 0;

volatile unsigned char *vram;       // Wskaźnik na prawdziwą kartę wideo (LFB)
Pixel *backbuffer;                  // Ukryty brudnopis przydzielony przez malloc

// SYSTEM KOPIOWANIA PAMIĘCI (MEMCPY)
// Kopiuje n_bytes bajtów z 'source' do 'dest'. Rozkaz procesora "rep movsl" przenosi
// za jednym zamachem całe 32-bitowe słowa (4 bajty), a "rep movsb" dobiera resztę (0-3 bajty).
void memory_copy(unsigned char* source, unsigned char* dest, int n_bytes) {
    int words = n_bytes / 4;
    int rest  = n_bytes % 4;
    __asm__ volatile("cld; rep movsl" : "+S" (source), "+D" (dest), "+c" (words) : : "memory");
    __asm__ volatile("rep movsb"      : "+S" (source), "+D" (dest), "+c" (rest)  : : "memory");
}

// TRYB GRAFICZNY
// GRUB podaje: szerokość, wysokość, liczbę bitów na piksel, długość linii w bajtach oraz - dla
// trybów "RGB" - położenie i rozmiar każdej składowej koloru. Niczego z tego nie zakładamy.
int screen_init(const MultibootInfo* mbi) {
    if (mbi->framebuffer_type != 1) {
        kprintf("Ekran: tryb rodzaju %u - obsługujemy tylko tryby RGB (rodzaj 1)\n", mbi->framebuffer_type);
        return 0;
    }
    screen.width = (int)mbi->framebuffer_width;
    screen.height = (int)mbi->framebuffer_height;
    screen.pitch = (int)mbi->framebuffer_pitch;
    screen.bits_per_pixel = mbi->framebuffer_bpp;
    screen.bytes_per_pixel = (mbi->framebuffer_bpp + 7) / 8;        // 15 bitów to też dwa bajty
    screen.red_position = mbi->color_info[0];   screen.red_size = mbi->color_info[1];
    screen.green_position = mbi->color_info[2]; screen.green_size = mbi->color_info[3];
    screen.blue_position = mbi->color_info[4];  screen.blue_size = mbi->color_info[5];

    // Granice rozsądku. Dane pochodzą z zewnątrz, a od nich zależy, ile pamięci przydzielimy
    // i jak daleko będziemy pisać - bzdura w jednym polu to zapis poza pamięć karty.
    if (screen.width < 800 || screen.height < 600 || screen.width > 1920 || screen.height > 1200) {
        kprintf("Ekran: rozmiar %dx%d poza zakresem (od 800x600 do 1920x1200)\n", screen.width, screen.height);
        return 0;
    }
    if (screen.bytes_per_pixel < 2 || screen.bytes_per_pixel > 4) {
        kprintf("Ekran: %d bitów na piksel - obsługujemy 15, 16, 24 i 32\n", screen.bits_per_pixel);
        return 0;
    }
    if (screen.pitch < screen.width * screen.bytes_per_pixel || screen.pitch > screen.width * 8) {
        kprintf("Ekran: podejrzana długość linii (%d bajtów przy szerokości %d)\n", screen.pitch, screen.width);
        return 0;
    }
    if (screen.red_size < 1 || screen.red_size > 8 || screen.green_size < 1 || screen.green_size > 8 ||
        screen.blue_size < 1 || screen.blue_size > 8 ||
        screen.red_position + screen.red_size > 32 || screen.green_position + screen.green_size > 32 ||
        screen.blue_position + screen.blue_size > 32) {
        kprintf("Ekran: podejrzany opis składowych koloru (czerwona %d/%d, zielona %d/%d, niebieska %d/%d)\n", screen.red_position, screen.red_size,
                screen.green_position, screen.green_size, screen.blue_position, screen.blue_size);
        return 0;
    }

    // Najczęstszy dziś przypadek: 32 bity, czerwony od bitu 16, zielony od 8, niebieski od 0.
    // To dokładnie format brudnopisu - można kopiować całe linie bez przeliczania.
    screen.fast = (screen.bits_per_pixel == 32 && screen.red_position == 16 && screen.red_size == 8 &&
                   screen.green_position == 8 && screen.green_size == 8 &&
                   screen.blue_position == 0 && screen.blue_size == 8);
    screen.framebuffer_bytes = (unsigned int)screen.pitch * (unsigned int)screen.height;
    screen_width = screen.width;
    screen_height = screen.height;
    return 1;
}

void screen_report() {
    kprintf("Ekran: %dx%d, %d bitów na piksel (%d bajty), linia %d bajtów, obraz %u KB\n", screen.width, screen.height,
            screen.bits_per_pixel, screen.bytes_per_pixel, screen.pitch, screen.framebuffer_bytes / 1024);
    kprintf("      składowe: czerwona %d bitów od bitu %d, zielona %d od %d, niebieska %d od %d; kopiowanie %s\n",
            screen.red_size, screen.red_position, screen.green_size, screen.green_position,
            screen.blue_size, screen.blue_position, screen.fast ? "całymi liniami" : "z przeliczaniem każdego piksela");
}

// Jeden piksel brudnopisu - z kontrolą granic
void put_pixel(int x, int y, Pixel color) {
    if (x >= 0 && x < screen_width && y >= 0 && y < screen_height) backbuffer[y * screen_width + x] = color;
}

// Symbol 8x16 (matryca bitowa) w podanym kolorze.
// Tekst to najczęściej rysowana rzecz w całej grze, więc opłaca się rozróżnić dwa przypadki:
// symbol mieści się w całości na ekranie (prawie zawsze) - piszemy wprost, bez sprawdzania;
// symbol wystaje za krawędź - idziemy wolniejszą drogą, z kontrolą każdego piksela.
void draw_symbol(int pos_x, int pos_y, unsigned char* bitmap, int r, int g, int b) {
    Pixel color = RGB(r, g, b);
    if (pos_x >= 0 && pos_y >= 0 && pos_x + 8 <= screen_width && pos_y + 16 <= screen_height) {
        Pixel* row_start = backbuffer + pos_y * screen_width + pos_x;
        for (int row = 0; row < 16; row++) {
            unsigned char row_data = bitmap[row];
            if (row_data != 0) {                            // Pusty wiersz matrycy - nie ma czego rysować
                for (int col = 0; col < 8; col++) {
                    if (row_data & (128 >> col)) row_start[col] = color;
                }
            }
            row_start += screen_width;
        }
        return;
    }
    for (int row = 0; row < 16; row++) {
        unsigned char row_data = bitmap[row];
        for (int col = 0; col < 8; col++) {
            if (row_data & (128 >> col)) put_pixel(pos_x + col, pos_y + row, color);
        }
    }
}

// Szybkie czyszczenie brudnopisu (malowanie na jednolity ocean)
void clear_backbuffer() {
    Pixel ocean = RGB(0, 50, 200);
    for (int i = 0; i < screen_width * screen_height; i++) backbuffer[i] = ocean;
}

// Wypełnia prostokąt jednolitym kolorem. Prostokąt najpierw PRZYCINAMY do ekranu,
// a potem malujemy bez sprawdzania każdego piksela z osobna.
void fill_rect(int x, int y, int w, int h, int r, int g, int b) {
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > screen_width) w = screen_width - x;
    if (y + h > screen_height) h = screen_height - y;
    if (w <= 0 || h <= 0) return;

    Pixel color = RGB(r, g, b);
    for (int py = y; py < y + h; py++) {
        Pixel* row = backbuffer + py * screen_width + x;
        for (int px = 0; px < w; px++) row[px] = color;
    }
}

// Przelicza jeden kolor brudnopisu (8 bitów na składową) na piksel w formacie karty.
// Składowa krótsza niż 8 bitów traci najmłodsze bity: 8-bitowe 0xFF w polu 5-bitowym to 0x1F.
static unsigned int to_card_format(Pixel color) {
    unsigned int r = (color >> 16) & 0xFF, g = (color >> 8) & 0xFF, b = color & 0xFF;
    return ((r >> (8 - screen.red_size)) << screen.red_position) |
           ((g >> (8 - screen.green_size)) << screen.green_position) |
           ((b >> (8 - screen.blue_size)) << screen.blue_position);
}

// ODSŁONIĘCIE KURTYNY: brudnopis trafia do pamięci karty.
// Idziemy LINIA PO LINII, bo linia w pamięci karty może być dłuższa niż szerokość ekranu
// (pole 'pitch') - nadmiarowych bajtów na końcu linii nie wolno ruszać.
void swap_buffers() {
    unsigned char* line = (unsigned char*)vram;
    Pixel* source = backbuffer;

    if (screen.fast) {
        for (int y = 0; y < screen_height; y++) {
            memory_copy((unsigned char*)source, line, screen_width * 4);
            source += screen_width;
            line += screen.pitch;
        }
        return;
    }

    // 24 bity w kolejności B, G, R: trzy młodsze bajty piksela brudnopisu to dokładnie to, czego
    // chce karta. Zapisujemy od razu cztery bajty (jedno 32-bitowe słowo) i przesuwamy się o trzy:
    // czwarty, nadmiarowy bajt zaraz nadpisze następny piksel. Ostatni piksel linii zapisujemy
    // ostrożnie, bajt po bajcie - za nim może już nie być naszej pamięci.
    if (screen.bits_per_pixel == 24 && screen.red_position == 16 && screen.green_position == 8 && screen.blue_position == 0) {
        for (int y = 0; y < screen_height; y++) {
            unsigned char* out = line;
            int x;
            for (x = 0; x < screen_width - 1; x++) {
                *(unsigned int*)out = source[x];
                out += 3;
            }
            Pixel last = source[x];
            out[0] = (unsigned char)last; out[1] = (unsigned char)(last >> 8); out[2] = (unsigned char)(last >> 16);
            source += screen_width;
            line += screen.pitch;
        }
        return;
    }

    // 16 bitów w układzie 5-6-5 (najczęstszy tryb "High Color"): obcinamy każdą składową i sklejamy
    if (screen.bits_per_pixel == 16 && screen.red_position == 11 && screen.green_position == 5 && screen.blue_position == 0) {
        for (int y = 0; y < screen_height; y++) {
            unsigned short* out = (unsigned short*)line;
            for (int x = 0; x < screen_width; x++) {
                Pixel p = source[x];
                out[x] = (unsigned short)(((p >> 8) & 0xF800) | ((p >> 5) & 0x07E0) | ((p >> 3) & 0x001F));
            }
            source += screen_width;
            line += screen.pitch;
        }
        return;
    }

    // Droga ogólna, dla każdego innego układu: piksel przeliczamy według opisu składowych
    // i zapisujemy tyloma bajtami, ile ma piksel karty. Bajty idą od najmłodszego - tak układa
    // liczby procesor x86. To najwolniejsza ścieżka; istnieje po to, żeby obraz był poprawny zawsze.
    for (int y = 0; y < screen_height; y++) {
        unsigned char* out = line;
        for (int x = 0; x < screen_width; x++) {
            unsigned int value = to_card_format(source[x]);
            out[0] = (unsigned char)value;
            out[1] = (unsigned char)(value >> 8);
            if (screen.bytes_per_pixel >= 3) out[2] = (unsigned char)(value >> 16);
            if (screen.bytes_per_pixel == 4) out[3] = (unsigned char)(value >> 24);
            out += screen.bytes_per_pixel;
        }
        source += screen_width;
        line += screen.pitch;
    }
}

// POMIAR: ile trwa narysowanie klatki, a ile samo przeniesienie jej na ekran.
// Pętla gry woła screen_frame_begin() przed rysowaniem, a na końcu klatki screen_present() zamiast swap_buffers().
// Liczymy średnią z ostatnich 100 klatek - pojedyncza klatka bywa przypadkowo długa.
static unsigned long long frame_started_ns, swap_started_ns;
static unsigned int sum_draw_us, sum_swap_us, frames_in_sum;
static unsigned int average_draw_us, average_swap_us;       // Wynik ostatniej pełnej setki
static unsigned int frames_total;

void screen_frame_begin() {
    frame_started_ns = hpet_now_ns();
}

void screen_present() {
    swap_started_ns = hpet_now_ns();
    swap_buffers();
    unsigned long long now = hpet_now_ns();
    sum_draw_us += (unsigned int)((swap_started_ns - frame_started_ns) / 1000);
    sum_swap_us += (unsigned int)((now - swap_started_ns) / 1000);
    frames_total++;
    if (++frames_in_sum == 100) {
        average_draw_us = sum_draw_us / 100;
        average_swap_us = sum_swap_us / 100;
        sum_draw_us = sum_swap_us = frames_in_sum = 0;
    }
}

void screen_stats_report() {
    kprintf("[%u] ", global_ticks);
    screen_report();
    if (!hpet_present) { kprintf("      pomiar klatek wymaga zegara HPET\n"); return; }
    kprintf("      klatek: %u; średnio z ostatnich 100: rysowanie %u us, przeniesienie na ekran %u us, razem %u us\n",
            frames_total, average_draw_us, average_swap_us, average_draw_us + average_swap_us);
}
