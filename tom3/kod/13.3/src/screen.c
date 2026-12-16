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
#include "vmm.h"

ScreenMode screen;
int screen_width = 0, screen_height = 0;

volatile unsigned char *vram;       // Wskaźnik na prawdziwą kartę wideo (LFB)
Pixel *backbuffer;                  // Ukryty brudnopis przydzielony przez malloc

// ŚLAD ZMIAN
// Ekran dzielimy na kratki 16x16 pikseli (tyle, ile ma pole mapy). Każda funkcja rysująca
// odnotowuje, po których kratkach przejechała. Z tego śladu korzystają dwie strony:
//   - mapa: w następnej klatce odmaluje tylko te pola, po których coś narysowano (trzeba je "wyczyścić"),
//   - swap_buffers: na kartę wyśle tylko kratki ruszone w tej albo poprzedniej klatce.
// Sama mapa rysuje pod wyłączonym śladem: pole odmalowane takim samym obrazkiem nie jest "zmianą".
#define CELL 16
#define MAX_CELLS_X (1920 / CELL)
#define MAX_CELLS_Y (1200 / CELL)
static unsigned char damage_a[MAX_CELLS_X * MAX_CELLS_Y], damage_b[MAX_CELLS_X * MAX_CELLS_Y];
static unsigned char* damage_now = damage_a;        // Ślad zbierany w bieżącej klatce
static unsigned char* damage_prev = damage_b;       // Ślad z poprzedniej klatki
static int cells_x, cells_y;
static int damage_enabled = 1;
static int full_next = 1, full_this = 1;            // "Wszystko do odmalowania": następna klatka / bieżąca

void screen_damage(int x, int y, int w, int h) {
    if (!damage_enabled || w <= 0 || h <= 0) return;
    int x0 = x / CELL, y0 = y / CELL, x1 = (x + w - 1) / CELL, y1 = (y + h - 1) / CELL;
    if (x < 0) x0 = 0;
    if (y < 0) y0 = 0;
    if (x1 >= cells_x) x1 = cells_x - 1;
    if (y1 >= cells_y) y1 = cells_y - 1;
    for (int cy = y0; cy <= y1; cy++) {
        for (int cx = x0; cx <= x1; cx++) damage_now[cy * MAX_CELLS_X + cx] = 1;
    }
}

void screen_damage_pause(int paused) { damage_enabled = !paused; }
void screen_invalidate() { full_next = 1; }                                 // Następna klatka: wszystko od nowa
int  screen_full_frame() { return full_this; }
int  screen_cell_dirty(int cx, int cy) { return damage_prev[cy * MAX_CELLS_X + cx]; }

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
// Program rozruchowy podaje: szerokość, wysokość, liczbę bitów na piksel, długość linii w bajtach oraz - dla
// trybów "RGB" - położenie i rozmiar każdej składowej koloru. Niczego z tego nie zakładamy.
int screen_init(const BootInfo* info) {
    screen.width = (int)info->width;
    screen.height = (int)info->height;
    screen.pitch = (int)info->pitch;
    screen.bits_per_pixel = (int)info->bits_per_pixel;
    screen.bytes_per_pixel = ((int)info->bits_per_pixel + 7) / 8;      // 15 bitów to też dwa bajty
    screen.red_position = info->red_position;     screen.red_size = info->red_size;
    screen.green_position = info->green_position; screen.green_size = info->green_size;
    screen.blue_position = info->blue_position;   screen.blue_size = info->blue_size;

    // Granice rozsądku. Dane pochodzą z zewnątrz, a od nich zależy, ile pamięci przydzielimy
    // i jak daleko będziemy pisać - bzdura w jednym polu to zapis poza pamięć karty.
    screen.full_width = screen.width;
    screen.full_height = screen.height;
    screen.origin_bytes = 0;
    if (screen.width < 800 || screen.height < 600 || screen.width > 8192 || screen.height > 8192) {
        kprintf("Ekran: rozmiar %dx%d poza zakresem (od 800x600)\n", screen.width, screen.height);
        return 0;
    }
    if (screen.bytes_per_pixel < 2 || screen.bytes_per_pixel > 4) {
        kprintf("Ekran: %d bitów na piksel - obsługujemy 15, 16, 24 i 32\n", screen.bits_per_pixel);
        return 0;
    }
    if (screen.pitch < screen.full_width * screen.bytes_per_pixel || screen.pitch > screen.full_width * 8) {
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
    screen.framebuffer_bytes = (unsigned int)screen.pitch * (unsigned int)screen.full_height;

    // OKNO W EKRANIE. Tablice gry (ślad zmian, brudnopis) są policzone na ekran do 1920x1200.
    // Dawniej większy ekran odrzucaliśmy - i jądro kończyło pracę, zanim cokolwiek pokazało.
    // Na prawdziwym komputerze to realny przypadek: monitor 2560x1440 albo 4K i firmware, które
    // innego trybu nie oferuje. Teraz bierzemy środkowy prostokąt; reszta ekranu zostaje czarna.
    if (screen.width > 1920) screen.width = 1920;
    if (screen.height > 1200) screen.height = 1200;
    screen.origin_bytes = (unsigned int)((screen.full_height - screen.height) / 2) * (unsigned int)screen.pitch
                        + (unsigned int)((screen.full_width - screen.width) / 2) * (unsigned int)screen.bytes_per_pixel;
    screen_width = screen.width;
    screen_height = screen.height;
    cells_x = (screen.width + CELL - 1) / CELL;
    cells_y = (screen.height + CELL - 1) / CELL;
    screen_reset_clip();
    return 1;
}

void screen_report() {
    kprintf("Ekran: %dx%d, %d bitów na piksel (%d bajty), linia %d bajtów, obraz %u KB\n", screen.full_width, screen.full_height,
            screen.bits_per_pixel, screen.bytes_per_pixel, screen.pitch, screen.framebuffer_bytes / 1024);
    if (screen.width != screen.full_width || screen.height != screen.full_height)
        kprintf("      to więcej, niż umie gra: zajmie środkowy prostokąt %dx%d, reszta ekranu zostanie czarna\n", screen.width, screen.height);
    kprintf("      składowe: czerwona %d bitów od bitu %d, zielona %d od %d, niebieska %d od %d; kopiowanie %s\n",
            screen.red_size, screen.red_position, screen.green_size, screen.green_position,
            screen.blue_size, screen.blue_position, screen.fast ? "całymi liniami" : "z przeliczaniem każdego piksela");
}

// PRZYCINANIE
// Wszystkie funkcje rysujące trzymają się "okna przycinania": prostokąta, poza który nie wolno
// im wyjść. Zwykle jest nim cały ekran. Menedżer okien zawęża go na czas rysowania wnętrza okna -
// dzięki temu napis dłuższy niż okno urywa się na jego krawędzi, zamiast wylać się na sąsiada.
// Granice są "od-do": x0 i y0 należą do prostokąta, x1 i y1 już nie.
int clip_x0 = 0, clip_y0 = 0, clip_x1 = 0, clip_y1 = 0;

void screen_reset_clip() {
    clip_x0 = 0; clip_y0 = 0; clip_x1 = screen_width; clip_y1 = screen_height;
}

void screen_set_clip(int x, int y, int w, int h) {
    clip_x0 = x < 0 ? 0 : x;
    clip_y0 = y < 0 ? 0 : y;
    clip_x1 = x + w > screen_width ? screen_width : x + w;
    clip_y1 = y + h > screen_height ? screen_height : y + h;
    if (clip_x1 < clip_x0) clip_x1 = clip_x0;       // Pusty prostokąt: nic się nie narysuje
    if (clip_y1 < clip_y0) clip_y1 = clip_y0;
}

// Jeden piksel brudnopisu - z kontrolą granic
void put_pixel(int x, int y, Pixel color) {
    if (x >= clip_x0 && x < clip_x1 && y >= clip_y0 && y < clip_y1) {
        backbuffer[y * screen_width + x] = color;
        if (damage_enabled) damage_now[(y / CELL) * MAX_CELLS_X + x / CELL] = 1;
    }
}

// Symbol 8x16 (matryca bitowa) w podanym kolorze.
// Tekst to najczęściej rysowana rzecz w całej grze, więc opłaca się rozróżnić dwa przypadki:
// symbol mieści się w całości na ekranie (prawie zawsze) - piszemy wprost, bez sprawdzania;
// symbol wystaje za krawędź - idziemy wolniejszą drogą, z kontrolą każdego piksela.
void draw_symbol(int pos_x, int pos_y, unsigned char* bitmap, int r, int g, int b) {
    Pixel color = RGB(r, g, b);
    if (pos_x >= clip_x0 && pos_y >= clip_y0 && pos_x + 8 <= clip_x1 && pos_y + 16 <= clip_y1) {
        screen_damage(pos_x, pos_y, 8, 16);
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
    if (x < clip_x0) { w -= clip_x0 - x; x = clip_x0; }
    if (y < clip_y0) { h -= clip_y0 - y; y = clip_y0; }
    if (x + w > clip_x1) w = clip_x1 - x;
    if (y + h > clip_y1) h = clip_y1 - y;
    if (w <= 0 || h <= 0) return;

    screen_damage(x, y, w, h);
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

// PRZENIESIENIE PROSTOKĄTA: wycinek brudnopisu trafia do pamięci karty, w jej formacie.
// Idziemy LINIA PO LINII, bo linia w pamięci karty może być dłuższa niż szerokość ekranu
// (pole 'pitch') - nadmiarowych bajtów na końcu linii nie wolno ruszać.
// Wołający gwarantuje, że prostokąt mieści się na ekranie.
static void present_rect(int x, int y, int w, int h) {
    for (int row = y; row < y + h; row++) {
        const Pixel* source = backbuffer + row * screen_width + x;
        unsigned char* out = (unsigned char*)vram + row * screen.pitch + x * screen.bytes_per_pixel;

        if (screen.fast) {
            // Format karty = format brudnopisu: kopiujemy cały kawałek linii naraz
            memory_copy((unsigned char*)source, out, w * 4);
        } else if (screen.bits_per_pixel == 24 && screen.red_position == 16 && screen.green_position == 8 && screen.blue_position == 0) {
            // 24 bity w kolejności B, G, R: trzy młodsze bajty piksela brudnopisu to dokładnie to, czego chce karta
            for (int i = 0; i < w; i++) {
                Pixel p = source[i];
                out[0] = (unsigned char)p; out[1] = (unsigned char)(p >> 8); out[2] = (unsigned char)(p >> 16);
                out += 3;
            }
        } else if (screen.bits_per_pixel == 16 && screen.red_position == 11 && screen.green_position == 5 && screen.blue_position == 0) {
            // 16 bitów w układzie 5-6-5 (najczęstszy tryb "High Color"): obcinamy każdą składową i sklejamy
            unsigned short* out16 = (unsigned short*)out;
            for (int i = 0; i < w; i++) {
                Pixel p = source[i];
                out16[i] = (unsigned short)(((p >> 8) & 0xF800) | ((p >> 5) & 0x07E0) | ((p >> 3) & 0x001F));
            }
        } else {
            // Droga ogólna, dla każdego innego układu: piksel przeliczamy według opisu składowych i zapisujemy
            // tyloma bajtami, ile ma piksel karty. Bajty idą od najmłodszego - tak układa liczby procesor x86.
            for (int i = 0; i < w; i++) {
                unsigned int value = to_card_format(source[i]);
                out[0] = (unsigned char)value;
                out[1] = (unsigned char)(value >> 8);
                if (screen.bytes_per_pixel >= 3) out[2] = (unsigned char)(value >> 16);
                if (screen.bytes_per_pixel == 4) out[3] = (unsigned char)(value >> 24);
                out += screen.bytes_per_pixel;
            }
        }
    }
}

// TYLKO TO, CO SIĘ ZMIENIŁO
// Z klatki na klatkę zmienia się zwykle drobna część obrazu: kursor, zegar, kilka jednostek.
// Trzy sposoby wysłania klatki na kartę: zawsze całość; porównanie z kopią tego, co JEST TERAZ
// na ekranie (blok po bloku - wysyłamy tylko bloki, które się różnią); ślad zmian (wysyłamy kratki,
// po których coś narysowano). Który jest najszybszy, pokazuje pomiar pod klawiszem /.
#define BLOCK_W 32
#define BLOCK_H 16

Pixel* shown = 0;                           // Co jest teraz na ekranie; 0 = jeszcze nie przydzielono
// Sposób wysyłania obrazu na kartę (klawisz . przełącza):
//   0 = zawsze cały obraz,  1 = porównanie z poprzednią klatką,  2 = ślad zmian (domyślnie)
int screen_mode = SCREEN_MODE_DAMAGE;
static unsigned int pixels_sent, pixels_seen;   // Do raportu: ile pikseli wysłaliśmy, ile mogliśmy

// Porównuje dwa ciągi 32-bitowych słów. Rozkaz "repe cmpsl" porównuje słowo po słowie,
// dopóki są równe; po wyjściu flaga "zero" mówi, czy doszedł do końca bez różnicy.
static int words_differ(const Pixel* a, const Pixel* b, int count) {
    unsigned char same;
    __asm__ volatile("cld; repe cmpsl; sete %0" : "=q" (same), "+S" (a), "+D" (b), "+c" (count) : : "cc", "memory");
    return !same;
}

// Cały ekran naraz - bez porównywania. Tak rysuje się pierwszą klatkę i ekran awarii.
void swap_buffers_full() {
    present_rect(0, 0, screen_width, screen_height);
    if (shown != 0) memory_copy((unsigned char*)backbuffer, (unsigned char*)shown, screen_width * screen_height * 4);
    pixels_sent += (unsigned int)(screen_width * screen_height);
}

// SPOSÓB 1: porównanie z kopią ekranu, blok po bloku
static void swap_by_comparing() {
    for (int y = 0; y < screen_height; y += BLOCK_H) {
        int h = (y + BLOCK_H <= screen_height) ? BLOCK_H : screen_height - y;
        for (int x = 0; x < screen_width; x += BLOCK_W) {
            int w = (x + BLOCK_W <= screen_width) ? BLOCK_W : screen_width - x;

            // Blok się zmienił, jeśli różni się choć jedna jego linia
            int changed = 0;
            for (int row = y; row < y + h && !changed; row++) {
                changed = words_differ(backbuffer + row * screen_width + x, shown + row * screen_width + x, w);
            }
            if (!changed) continue;

            pixels_sent += (unsigned int)(w * h);
            present_rect(x, y, w, h);
            for (int row = y; row < y + h; row++) {         // Kopia "co jest na ekranie" musi nadążać
                memory_copy((unsigned char*)(backbuffer + row * screen_width + x), (unsigned char*)(shown + row * screen_width + x), w * 4);
            }
        }
    }
}

// SPOSÓB 2: ślad zmian. Niczego nie porównujemy - wiemy, które kratki ruszono w tej klatce
// (damage_now) i które odmalowano po poprzedniej (damage_prev). Sąsiednie kratki w wierszu
// łączymy w jeden prostokąt, żeby wysłać je jednym kopiowaniem.
static void swap_by_damage() {
    for (int cy = 0; cy < cells_y; cy++) {
        int y = cy * CELL, h = (y + CELL <= screen_height) ? CELL : screen_height - y;
        int cx = 0;
        while (cx < cells_x) {
            if (!damage_now[cy * MAX_CELLS_X + cx] && !damage_prev[cy * MAX_CELLS_X + cx]) { cx++; continue; }
            int start = cx;
            while (cx < cells_x && (damage_now[cy * MAX_CELLS_X + cx] || damage_prev[cy * MAX_CELLS_X + cx])) cx++;
            int x = start * CELL, w = cx * CELL - x;
            if (x + w > screen_width) w = screen_width - x;
            pixels_sent += (unsigned int)(w * h);
            present_rect(x, y, w, h);
        }
    }
}

// ODSŁONIĘCIE KURTYNY
void swap_buffers() {
    pixels_seen += (unsigned int)(screen_width * screen_height);
    if (full_this || screen_mode == SCREEN_MODE_FULL || (screen_mode == SCREEN_MODE_COMPARE && shown == 0)) swap_buffers_full();
    else if (screen_mode == SCREEN_MODE_COMPARE) swap_by_comparing();
    else swap_by_damage();
}

// Początek klatki: ślad bieżący staje się poprzednim, a nowy zaczynamy od zera
static void damage_next_frame() {
    unsigned char* t = damage_prev; damage_prev = damage_now; damage_now = t;
    for (int i = 0; i < MAX_CELLS_X * cells_y; i++) damage_now[i] = 0;
    full_this = full_next;
    full_next = 0;
}

void screen_toggle_mode() {
    static const char* names[3] = { "zawsze cały obraz", "porównanie z poprzednią klatką", "ślad zmian (rysujemy i wysyłamy tylko ruszone kratki)" };
    screen_mode = (screen_mode + 1) % 3;
    screen_invalidate();
    kprintf("[%u] Ekran: sposób nr %d - %s\n", global_ticks, screen_mode, names[screen_mode]);
}

// POMIAR: ile trwa narysowanie klatki, a ile samo przeniesienie jej na ekran.
// Pętla gry woła screen_frame_begin() przed rysowaniem, a na końcu klatki screen_present() zamiast swap_buffers().
// Liczymy średnią z ostatnich 100 klatek - pojedyncza klatka bywa przypadkowo długa.
static unsigned long long frame_started_ns, swap_started_ns;
static unsigned int sum_draw_us, sum_swap_us, frames_in_sum;
static unsigned int average_draw_us, average_swap_us;       // Wynik ostatniej pełnej setki
static unsigned int frames_total;
static unsigned int sent_permille = 1000;

void screen_frame_begin() {
    damage_next_frame();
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
        // Jaka część ekranu naprawdę trafiła na kartę w tej setce klatek (w dziesiątych częściach procenta)
        sent_permille = pixels_seen ? (unsigned int)((unsigned long long)pixels_sent * 1000 / pixels_seen) : 1000;
        sum_draw_us = sum_swap_us = frames_in_sum = 0;
        pixels_sent = pixels_seen = 0;
    }
}

void screen_stats_report() {
    kprintf("[%u] ", global_ticks);
    screen_report();
    if (!hpet_present) { kprintf("      pomiar klatek wymaga zegara HPET\n"); return; }
    kprintf("      klatek: %u; średnio z ostatnich 100: rysowanie %u us, przeniesienie na ekran %u us, razem %u us\n",
            frames_total, average_draw_us, average_swap_us, average_draw_us + average_swap_us);
    kprintf("      sposób wysyłania nr %d; na kartę trafiło średnio %u.%u%% obrazu\n", screen_mode, sent_permille / 10, sent_permille % 10);
    kprintf("      pamięć ekranu: zapis %s\n", write_combine_on ? "łączony (WC)" : "bez łączenia (jak zostawiło firmware)");
}
