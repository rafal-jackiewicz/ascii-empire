// --- PLIK: src/text.c ---
// Pismo. Trzy sprawy, każda osobno:
//   1. UTF-8: jak z ciągu bajtów odczytać numery znaków (dowolnych, nie tylko polskich),
//   2. PSF: jak z pliku czcionki wydobyć obrazki znaków i spis "numer znaku -> obrazek",
//   3. rysowanie: jak postawić obrazek o dowolnej szerokości i wysokości na brudnopisie.

#include "kprintf.h"
#include "timer.h"
#include "heap.h"
#include "vfs.h"
#include "screen.h"
#include "monitor.h"
#include "text.h"

// =====================================================================
// 1. UTF-8
// Każdy znak Unicode ma numer (kod). UTF-8 zapisuje go na 1-4 bajtach:
//   0xxxxxxx                              kody 0-127 (ASCII, bez zmian)
//   110xxxxx 10xxxxxx                     kody 128-2047 (tu mieszczą się polskie litery)
//   1110xxxx 10xxxxxx 10xxxxxx            kody do 65535
//   11110xxx 10xxxxxx 10xxxxxx 10xxxxxx   kody do 1114111
// Pierwszy bajt mówi, ile bajtów ma znak; każdy następny zaczyna się bitami 10.
// =====================================================================
unsigned int utf8_decode(const unsigned char** text) {
    const unsigned char* p = *text;
    unsigned int first = p[0], code;
    int extra;                                              // Ile bajtów "ciągu dalszego" powinno nastąpić

    if (first < 0x80)                { *text = p + 1; return first; }
    else if ((first & 0xE0) == 0xC0) { code = first & 0x1F; extra = 1; }
    else if ((first & 0xF0) == 0xE0) { code = first & 0x0F; extra = 2; }
    else if ((first & 0xF8) == 0xF0) { code = first & 0x07; extra = 3; }
    else                             { *text = p + 1; return 0xFFFD; }   // Bajt 10xxxxxx albo 11111xxx na początku znaku

    for (int i = 1; i <= extra; i++) {
        // Każdy bajt ciągu dalszego MUSI mieć postać 10xxxxxx. Sprawdzamy to, zanim po niego sięgniemy
        // dalej: koniec napisu (bajt zerowy) też nie spełnia warunku, więc nie wyjdziemy poza napis.
        if ((p[i] & 0xC0) != 0x80) { *text = p + 1; return 0xFFFD; }
        code = (code << 6) | (p[i] & 0x3F);
    }
    // Ten sam znak dałoby się zapisać "na okrągło", dłuższym ciągiem (na przykład ukośnik jako C0 AF).
    // Standard tego zabrania - takie sztuczki służyły do omijania filtrów nazw plików.
    static const unsigned int smallest[4] = { 0, 0x80, 0x800, 0x10000 };
    if (code < smallest[extra] || code > 0x10FFFF || (code >= 0xD800 && code <= 0xDFFF)) { *text = p + 1; return 0xFFFD; }

    *text = p + extra + 1;
    return code;
}

// Działanie odwrotne: numer znaku -> bajty UTF-8. Zwraca liczbę zapisanych bajtów (1-4).
int utf8_encode(unsigned int code, char* out) {
    if (code < 0x80)    { out[0] = (char)code; return 1; }
    if (code < 0x800)   { out[0] = (char)(0xC0 | (code >> 6)); out[1] = (char)(0x80 | (code & 0x3F)); return 2; }
    if (code < 0x10000) { out[0] = (char)(0xE0 | (code >> 12)); out[1] = (char)(0x80 | ((code >> 6) & 0x3F)); out[2] = (char)(0x80 | (code & 0x3F)); return 3; }
    out[0] = (char)(0xF0 | (code >> 18)); out[1] = (char)(0x80 | ((code >> 12) & 0x3F));
    out[2] = (char)(0x80 | ((code >> 6) & 0x3F)); out[3] = (char)(0x80 | (code & 0x3F));
    return 4;
}

// =====================================================================
// 2. CZCIONKI
// =====================================================================
static Font builtin_font, file_font_normal, file_font_big;
Font* font_normal = &builtin_font;
Font* font_big = &builtin_font;
static unsigned int lookups_missing = 0;        // Ile razy poproszono o znak, którego czcionka nie ma

// Sortowanie spisu kodów (przez wstawianie - spis ma około tysiąca pozycji i sortujemy go raz)
static void sort_map(FontMapEntry* map, int count) {
    for (int i = 1; i < count; i++) {
        FontMapEntry entry = map[i];
        int j = i - 1;
        while (j >= 0 && map[j].code > entry.code) { map[j + 1] = map[j]; j--; }
        map[j + 1] = entry;
    }
}

// Szukanie połowieniem: spis jest posortowany, więc każde porównanie odrzuca połowę pozycji.
// Tysiąc pozycji to najwyżej dziesięć porównań. Zwraca numer glifu albo -1.
static int map_find(const Font* font, unsigned int code) {
    int low = 0, high = font->map_count - 1;
    while (low <= high) {
        int middle = (low + high) / 2;
        if (font->map[middle].code == code) return font->map[middle].glyph;
        if (font->map[middle].code < code) low = middle + 1; else high = middle - 1;
    }
    return -1;
}

// Po zbudowaniu spisu: sortowanie, skrót dla ASCII i wybór znaku zastępczego
static void finish_font(Font* font) {
    sort_map(font->map, font->map_count);
    for (int code = 0; code < 128; code++) {
        int glyph = map_find(font, (unsigned int)code);
        font->ascii[code] = glyph < 0 ? 0xFFFF : (unsigned short)glyph;
    }
    int replacement = map_find(font, 0xFFFD);           // Znak zastępczy Unicode (romb z pytajnikiem)...
    if (replacement < 0) replacement = map_find(font, '?');    // ...a gdy go nie ma - zwykły pytajnik
    font->missing_glyph = replacement < 0 ? 0 : replacement;
}

static int glyph_for(const Font* font, unsigned int code) {
    if (code < 128 && font->ascii[code] != 0xFFFF) return font->ascii[code];
    int glyph = code < 128 ? -1 : map_find(font, code);
    if (glyph < 0) { lookups_missing++; return font->missing_glyph; }
    return glyph;
}

// Czcionka wbudowana: tablica z tomu 2 opisana tą samą strukturą co czcionki z plików
static void build_builtin_font() {
    static FontMapEntry map[FONT_GLYPHS];
    for (int i = 0; i < FONT_ASCII; i++)  { map[i].code = 32 + i; map[i].glyph = (unsigned short)i; }
    for (int i = 0; i < FONT_POLISH; i++) { map[FONT_ASCII + i].code = font_polish_codes[i]; map[FONT_ASCII + i].glyph = (unsigned short)(FONT_ASCII + i); }
    builtin_font.name = "wbudowana (tom 2)";
    builtin_font.width = 8; builtin_font.height = 16; builtin_font.row_bytes = 1; builtin_font.glyph_bytes = 16;
    builtin_font.glyph_count = FONT_GLYPHS;
    builtin_font.glyphs = (const unsigned char*)font8x16;
    builtin_font.map = map;
    builtin_font.map_count = FONT_GLYPHS;
    finish_font(&builtin_font);
}

// NAGŁÓWKI PLIKÓW PSF ("PC Screen Font" - format czcionek konsoli Linuksa)
typedef struct {
    unsigned char magic[2];         // 0x36 0x04
    unsigned char mode;             // Bit 0: 512 znaków zamiast 256; bit 1: plik ma spis Unicode
    unsigned char height;           // Wysokość znaku; szerokość to zawsze 8
} __attribute__((packed)) Psf1Header;

typedef struct {
    unsigned char magic[4];         // 0x72 0xB5 0x4A 0x86
    unsigned int version;
    unsigned int header_size;       // Gdzie zaczynają się obrazki znaków
    unsigned int flags;             // Bit 0: plik ma spis Unicode
    unsigned int glyph_count;
    unsigned int glyph_bytes;       // Ile bajtów zajmuje jeden znak
    unsigned int height, width;
} __attribute__((packed)) Psf2Header;

// SPIS UNICODE W PLIKU PSF
// Po obrazkach znaków następuje, dla każdego glifu po kolei, lista kodów, pod którymi ma być
// dostępny (jeden obrazek może służyć kilku znakom - na przykład łacińskie A i greckie Alfa).
//   PSF1: kody 16-bitowe; 0xFFFF kończy listę glifu, 0xFFFE zaczyna "sekwencje" (pomijamy je).
//   PSF2: kody zapisane w UTF-8; bajt 0xFF kończy listę, 0xFE zaczyna sekwencje.
// Funkcja jest wołana dwa razy: najpierw tylko liczy pozycje (map == 0), potem je wpisuje.
static int read_unicode_table(const unsigned char* table, unsigned int length, int psf2, int glyph_count, FontMapEntry* map) {
    const unsigned char* p = table;
    const unsigned char* end = table + length;
    int glyph = 0, count = 0, in_sequence = 0;
    while (p < end && glyph < glyph_count) {
        unsigned int code;
        if (psf2) {
            if (*p == 0xFF) { glyph++; in_sequence = 0; p++; continue; }
            if (*p == 0xFE) { in_sequence = 1; p++; continue; }
            // Dekoder zatrzyma się na bajcie 0xFF/0xFE (nie pasują do wzoru 10xxxxxx), więc nie wybiegnie poza listę.
            // A gdy urwany plik kończy się w połowie znaku? Za końcem pliku leżą cztery zera (patrz font_load_psf).
            code = utf8_decode(&p);
        } else {
            if (p + 1 >= end) break;
            code = p[0] | (p[1] << 8);
            p += 2;
            if (code == 0xFFFF) { glyph++; in_sequence = 0; continue; }
            if (code == 0xFFFE) { in_sequence = 1; continue; }
        }
        if (in_sequence) continue;
        if (map != 0) { map[count].code = code; map[count].glyph = (unsigned short)glyph; }
        count++;
    }
    return count;
}

int font_load_psf(const char* path, Font* font) {
    int fd = vfs_open(path, O_READ);
    if (fd < 0) { kprintf("Pismo: nie ma pliku %s\n", path); return 0; }
    int size = vfs_size(fd);
    if (size < (int)sizeof(Psf1Header) || size > 1024 * 1024) {
        kprintf("Pismo: plik %s ma podejrzany rozmiar (%d bajtów)\n", path, size);
        vfs_close(fd);
        return 0;
    }
    // Plik zostaje w pamięci na stałe: obrazki znaków czytamy wprost z niego przy każdym rysowaniu.
    // Cztery bajty zapasu wypełniamy zerami: dekoder UTF-8 sięga najwyżej trzy bajty za początek znaku,
    // a zero zatrzymuje go tak samo jak koniec napisu - urwany spis kodów nie wyprowadzi go poza bufor.
    unsigned char* data = (unsigned char*)malloc((unsigned int)size + 4);
    if (data == 0) { vfs_close(fd); return 0; }
    data[size] = data[size + 1] = data[size + 2] = data[size + 3] = 0;
    int done = 0;
    while (done < size) {
        int got = vfs_read(fd, data + done, (unsigned int)(size - done));
        if (got <= 0) break;
        done += got;
    }
    vfs_close(fd);
    if (done != size) { kprintf("Pismo: plik %s urwał się\n", path); free(data); return 0; }

    unsigned int glyph_count, glyph_bytes, width, height, glyphs_offset;
    int has_table, psf2;
    const Psf2Header* h2 = (const Psf2Header*)data;
    const Psf1Header* h1 = (const Psf1Header*)data;
    if (size >= (int)sizeof(Psf2Header) && h2->magic[0] == 0x72 && h2->magic[1] == 0xB5 && h2->magic[2] == 0x4A && h2->magic[3] == 0x86) {
        psf2 = 1;
        glyph_count = h2->glyph_count; glyph_bytes = h2->glyph_bytes; width = h2->width; height = h2->height;
        glyphs_offset = h2->header_size;
        has_table = h2->flags & 1;
    } else if (h1->magic[0] == 0x36 && h1->magic[1] == 0x04) {
        psf2 = 0;
        glyph_count = (h1->mode & 1) ? 512 : 256; glyph_bytes = h1->height; width = 8; height = h1->height;
        glyphs_offset = sizeof(Psf1Header);
        has_table = h1->mode & 2;
    } else {
        kprintf("Pismo: %s nie jest plikiem PSF (nieznane bajty początkowe)\n", path);
        free(data);
        return 0;
    }

    // Kontrola: wymiary w granicach rozsądku, rozmiar znaku zgodny z wymiarami, obrazki mieszczą się w pliku
    unsigned int row_bytes = (width + 7) / 8;
    if (width < 4 || width > 32 || height < 6 || height > 64 || glyph_count < 96 || glyph_count > 4096 ||
        glyph_bytes != row_bytes * height || glyphs_offset > (unsigned int)size ||
        glyph_count * glyph_bytes > (unsigned int)size - glyphs_offset) {
        kprintf("Pismo: %s ma niespójny nagłówek (%ux%u, %u znaków po %u bajtów)\n", path, width, height, glyph_count, glyph_bytes);
        free(data);
        return 0;
    }
    if (!has_table) {
        kprintf("Pismo: %s nie ma spisu Unicode - nie wiedzielibyśmy, który obrazek to która litera\n", path);
        free(data);
        return 0;
    }

    const unsigned char* table = data + glyphs_offset + glyph_count * glyph_bytes;
    unsigned int table_length = (unsigned int)size - (glyphs_offset + glyph_count * glyph_bytes);
    int map_count = read_unicode_table(table, table_length, psf2, (int)glyph_count, 0);         // Przebieg 1: liczymy
    if (map_count < 96) { kprintf("Pismo: %s ma podejrzanie krótki spis Unicode (%d pozycji)\n", path, map_count); free(data); return 0; }
    FontMapEntry* map = (FontMapEntry*)malloc((unsigned int)map_count * sizeof(FontMapEntry));
    if (map == 0) { free(data); return 0; }
    read_unicode_table(table, table_length, psf2, (int)glyph_count, map);                       // Przebieg 2: wpisujemy

    font->name = path;
    font->width = (int)width; font->height = (int)height;
    font->row_bytes = (int)row_bytes; font->glyph_bytes = (int)glyph_bytes;
    font->glyph_count = (int)glyph_count;
    font->glyphs = data + glyphs_offset;
    font->map = map;
    font->map_count = map_count;
    finish_font(font);
    kprintf("Pismo: %s wczytana: format PSF%d, znaki %ux%u, obrazków %u, kodów Unicode %d\n", path, psf2 ? 2 : 1, width, height, glyph_count, map_count);
    return 1;
}

void fonts_init() {
    build_builtin_font();
    if (font_load_psf("/boot/terminus16.psf", &file_font_normal)) {
        // Całe rozmieszczenie napisów w grze zakłada znaki 8x16 - innej czcionki "zwykłej" nie przyjmujemy
        if (file_font_normal.width == 8 && file_font_normal.height == 16) font_normal = &file_font_normal;
        else kprintf("Pismo: czcionka zwykła musi mieć znaki 8x16 - zostaje wbudowana\n");
    }
    font_big = font_normal;
    if (font_load_psf("/boot/terminus32.psf", &file_font_big)) font_big = &file_font_big;
}

// SPRAWDZIAN DEKODERA: kilka napisów, dla których znamy poprawną odpowiedź - także celowo zepsutych.
// Dekoder, który czyta dane z zewnątrz (nazwy plików, tekst z sieci), musi być odporny na śmieci.
static int utf8_self_test() {
    static const struct { const char* bytes; unsigned int codes[3]; int count; } cases[] = {
        { "A",                { 0x41 }, 1 },                    // 1 bajt
        { "\xC5\xBC",         { 0x17C }, 1 },                   // ż - 2 bajty
        { "\xE2\x82\xAC",     { 0x20AC }, 1 },                  // € - 3 bajty
        { "\xF0\x9F\x98\x80", { 0x1F600 }, 1 },                 // buźka - 4 bajty
        { "\x80",             { 0xFFFD }, 1 },                  // sam bajt "ciągu dalszego"
        { "\xC5",             { 0xFFFD }, 1 },                  // znak urwany w połowie
        { "\xC5" "A",         { 0xFFFD, 0x41 }, 2 },            // urwany znak nie może "zjeść" następnej litery
        { "\xC0\xAF",         { 0xFFFD, 0xFFFD }, 2 },          // ukośnik zapisany "na okrągło" - zabronione
        { "\xED\xA0\x80",     { 0xFFFD, 0xFFFD, 0xFFFD }, 3 },  // kod z zakresu zarezerwowanego (0xD800)
    };
    int total = sizeof(cases) / sizeof(cases[0]), passed = 0;
    for (int i = 0; i < total; i++) {
        const unsigned char* p = (const unsigned char*)cases[i].bytes;
        int ok = 1, n = 0;
        while (*p != 0 && n < 3) {
            if (utf8_decode(&p) != cases[i].codes[n]) ok = 0;
            n++;
        }
        if (ok && n == cases[i].count && *p == 0) passed++;
        else kprintf("      UTF-8: przypadek nr %d NIE przeszedł\n", i + 1);
    }
    kprintf("      UTF-8: sprawdzian dekodera %d/%d %s\n", passed, total, passed == total ? "ZALICZONY" : "BŁĄD!");
    return passed == total;
}

void fonts_report() {
    kprintf("[%u] Pismo: czcionka zwykła \"%s\" %dx%d, %d obrazków, %d kodów; duża \"%s\" %dx%d, %d kodów; znaków nieznanych czcionce: %u\n",
            global_ticks, font_normal->name, font_normal->width, font_normal->height, font_normal->glyph_count, font_normal->map_count,
            font_big->name, font_big->width, font_big->height, font_big->map_count, lookups_missing);
    utf8_self_test();
}

// =====================================================================
// 3. RYSOWANIE
// =====================================================================
// Jeden znak. Obrazek to 'height' wierszy po 'row_bytes' bajtów; w każdym wierszu najstarszy
// bit pierwszego bajtu to lewy piksel.
static void draw_glyph(const Font* font, int glyph, int x, int y, Pixel color) {
    const unsigned char* bits = font->glyphs + glyph * font->glyph_bytes;
    int inside = x >= clip_x0 && y >= clip_y0 && x + font->width <= clip_x1 && y + font->height <= clip_y1;
    if (inside) screen_damage(x, y, font->width, font->height);     // Wariant z put_pixel zostawia ślad sam
    for (int row = 0; row < font->height; row++) {
        const unsigned char* line = bits + row * font->row_bytes;
        for (int col = 0; col < font->width; col++) {
            if (line[col >> 3] & (0x80 >> (col & 7))) {
                if (inside) backbuffer[(y + row) * screen_width + x + col] = color;
                else        put_pixel(x + col, y + row, color);
            }
        }
    }
}

void draw_text_font(const Font* font, int x, int y, const char* text, int r, int g, int b) {
    const unsigned char* p = (const unsigned char*)text;
    Pixel color = RGB(r, g, b);
    int start_x = x;
    while (*p != 0) {
        unsigned int code = utf8_decode(&p);
        if (code == '\n') {          // Nowa linia: wracamy do lewej krawędzi, wiersz niżej
            x = start_x;
            y += font->height;
            continue;
        }
        if (code != ' ') draw_glyph(font, glyph_for(font, code), x, y, color);     // Spacji nie trzeba rysować
        x += font->width;
    }
}

void draw_text(int x, int y, const char* text, int r, int g, int b) {
    draw_text_font(font_normal, x, y, text, r, g, b);
}

// Szerokość napisu liczymy w ZNAKACH, nie w bajtach - "żółw" to cztery znaki, choć siedem bajtów
int text_width(const Font* font, const char* text) {
    const unsigned char* p = (const unsigned char*)text;
    int width = 0, widest = 0;
    while (*p != 0) {
        unsigned int code = utf8_decode(&p);
        if (code == '\n') { width = 0; continue; }
        width += font->width;
        if (width > widest) widest = width;
    }
    return widest;
}

// PRÓBA PISMA (klawisz '): tablica z napisami w kilku alfabetach, w obu rozmiarach
static int demo_visible = 0;

void font_demo_toggle() {
    demo_visible = !demo_visible;
    if (demo_visible) fonts_report();
}

void font_demo_draw() {
    if (!demo_visible) return;
    int width = 640, height = 300;
    int x = (screen_width - width) / 2, y = (screen_height - height) / 2;
    fill_rect(x - 3, y - 3, width + 6, height + 6, 255, 215, 0);
    fill_rect(x, y, width, height, 20, 20, 40);

    const char* title = "Próba Pisma";
    draw_text_font(font_big, x + (width - text_width(font_big, title)) / 2, y + 10, title, 255, 215, 0);
    int line = y + 56;
    draw_text(x + 16, line, "Polski:    Zażółć gęślą jaźń. PCHNĄĆ W TĘ ŁÓDŹ JEŻA LUB OŚM SKRZYŃ FIG.", 255, 255, 255); line += 20;
    draw_text(x + 16, line, "Deutsch:   Zwölf Boxkämpfer jagen Viktor quer über den großen Sylter Deich.", 255, 255, 255); line += 20;
    draw_text(x + 16, line, "Čeština:   Příliš žluťoučký kůň úpěl ďábelské ódy.", 255, 255, 255); line += 20;
    draw_text(x + 16, line, "Ελληνικά:  Ξεσκεπάζω την ψυχοφθόρα βδελυγμία.", 255, 255, 255); line += 20;
    draw_text(x + 16, line, "Русский:   Съешь же ещё этих мягких французских булок.", 255, 255, 255); line += 20;
    draw_text(x + 16, line, "Znaki:     ← ↑ → ↓  ½ ¼ ° ± × ÷ € £ © §  ┌─┬─┐ ├─┼─┤ └─┴─┘  ░▒█ ♦ • √ ∞ ≠ ≤ ≥ Ω π", 255, 255, 255); line += 20;
    draw_text(x + 16, line, "Nieznane:  日本 😀 - czcionka ich nie ma, więc rysuje znak zastępczy", 200, 200, 220); line += 28;
    draw_text_font(font_big, x + 16, line, "Złoto: 150   Tura 12   Żółw", 120, 220, 140); line += font_big->height + 8;
    char info[120];
    ksnprintf(info, sizeof(info), "czcionka zwykła: %s    duża: %s", font_normal->name, font_big->name);
    draw_text(x + 16, line, info, 180, 180, 200);
}
