// --- PLIK: src/rtc.c ---
// Kalendarz. Układ RTC (zegar czasu rzeczywistego) to jedyny element komputera, który działa
// także po wyłączeniu zasilania - ma własną bateryjkę. Pamięta datę i godzinę.

#include "io.h"
#include "kprintf.h"
#include "timer.h"
#include "screen.h"
#include "text.h"
#include "rtc.h"

// Do układu RTC (i pamięci CMOS, z którą dzieli obudowę) prowadzą dwa porty:
// pod 0x70 wpisujemy NUMER rejestru, spod 0x71 odczytujemy jego wartość.
// UWAGA: my wyłącznie CZYTAMY. Zapis do portu 0x71 zmienia ustawienia komputera,
// które przetrwają wyłączenie zasilania - w tej książce nie robimy tego nigdzie.
static unsigned char cmos_read(unsigned char reg) {
    port_byte_out(0x70, reg);
    return port_byte_in(0x71);
}

// Układ przechowuje liczby w kodzie BCD: 0x59 znaczy pięćdziesiąt dziewięć (każda cyfra w osobnej połówce bajtu)
static int from_bcd(unsigned char value) { return (value >> 4) * 10 + (value & 0x0F); }

static void read_raw(unsigned char* raw) {
    static const unsigned char registers[7] = { 0x00, 0x02, 0x04, 0x07, 0x08, 0x09, 0x32 };   // s, min, h, dzień, miesiąc, rok, wiek
    for (int i = 0; i < 7; i++) raw[i] = cmos_read(registers[i]);
}

int rtc_read(DateTime* now) {
    // Raz na sekundę układ przestawia swoje liczniki i przez tę chwilę odczyt może dać bzdury
    // (na przykład 59 sekund przy już zmienionej minucie). Bit 7 rejestru A mówi "właśnie przestawiam".
    // Czekamy, aż zgaśnie, czytamy DWA razy i przyjmujemy wynik dopiero, gdy oba odczyty są takie same.
    unsigned char first[7], second[7];
    for (int attempt = 0; attempt < 100; attempt++) {
        for (int i = 0; i < 100000 && (cmos_read(0x0A) & 0x80); i++) { }
        read_raw(first);
        for (int i = 0; i < 100000 && (cmos_read(0x0A) & 0x80); i++) { }
        read_raw(second);
        int same = 1;
        for (int i = 0; i < 7; i++) if (first[i] != second[i]) same = 0;
        if (same) break;
    }

    unsigned char format = cmos_read(0x0B);     // Rejestr B: bit 2 = liczby dwójkowe (nie BCD), bit 1 = zegar 24-godzinny
    int binary = format & 0x04, full_day = format & 0x02;
    int pm = second[2] & 0x80;                  // W trybie 12-godzinnym najstarszy bit godziny oznacza popołudnie
    second[2] &= 0x7F;

    int value[7];
    for (int i = 0; i < 7; i++) value[i] = binary ? second[i] : from_bcd(second[i]);
    if (!full_day) value[2] = (value[2] % 12) + (pm ? 12 : 0);

    now->second = value[0]; now->minute = value[1]; now->hour = value[2];
    now->day = value[3];    now->month = value[4];
    // Rejestr wieku (0x32) nie jest gwarantowany. Jeśli zawiera coś dziwnego, przyjmujemy wiek XXI.
    int century = (value[6] >= 19 && value[6] <= 22) ? value[6] : 20;
    now->year = century * 100 + value[5];

    return now->month >= 1 && now->month <= 12 && now->day >= 1 && now->day <= 31 &&
           now->hour < 24 && now->minute < 60 && now->second < 60;
}

// ---------------------------------------------------------------------
// CZAS SYSTEMOWY
// Układ RTC czytamy tylko raz. Potem wystarczy zegar systemowy: prawdziwy czas to
// "chwila startu + liczba sekund, które minęły".
// ---------------------------------------------------------------------
static DateTime boot_time = { 2026, 1, 1, 12, 0, 0 };
static unsigned int boot_tick = 0;

static int is_leap(int year) { return (year % 4 == 0 && year % 100 != 0) || year % 400 == 0; }

static int days_in_month(int year, int month) {
    static const int days[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    return (month == 2 && is_leap(year)) ? 29 : days[month - 1];
}

// Dodaje do daty podaną liczbę dni, pilnując długości miesięcy i lat przestępnych
static void add_days(DateTime* t, unsigned int days) {
    while (days-- > 0) {
        if (++t->day > days_in_month(t->year, t->month)) {
            t->day = 1;
            if (++t->month > 12) { t->month = 1; t->year++; }
        }
    }
}

// Dodaje do daty podaną liczbę sekund: resztę z doby wpisuje w godzinę, pełne doby oddaje add_days
static void add_seconds(DateTime* t, unsigned int seconds) {
    unsigned int total = t->hour * 3600 + t->minute * 60 + t->second + seconds;
    unsigned int days = total / 86400;
    total %= 86400;
    t->hour = total / 3600; t->minute = total % 3600 / 60; t->second = total % 60;
    add_days(t, days);
}

void calendar_init() {
    DateTime now;
    if (rtc_read(&now)) {
        boot_time = now;
        kprintf("Kalendarz: zegar RTC wskazuje %04d-%02d-%02d %02d:%02d:%02d\n", now.year, now.month, now.day, now.hour, now.minute, now.second);
    } else {
        kprintf("Kalendarz: zegar RTC podał nieprawdopodobną datę - zaczynam od 2026-01-01 12:00\n");
    }
    boot_tick = global_ticks;
}

void clock_now(DateTime* now) {
    *now = boot_time;
    add_seconds(now, (global_ticks - boot_tick) / 100);
}

// Świat gry żyje szybciej: sekunda prawdziwego czasu to jeden dzień gry. Zaczyna od prawdziwej daty startu.
void game_date(DateTime* date) {
    *date = boot_time;
    date->hour = 12; date->minute = 0; date->second = 0;
    // Dni dodajemy wprost. Zamienione na sekundy (razy 86400) przepełniłyby 32 bity po niecałych 14 godzinach gry.
    add_days(date, (global_ticks - boot_tick) / 100);
}

int season_now() {
    DateTime date;
    game_date(&date);
    if (date.month >= 3 && date.month <= 5) return SEASON_SPRING;
    if (date.month >= 6 && date.month <= 8) return SEASON_SUMMER;
    if (date.month >= 9 && date.month <= 11) return SEASON_AUTUMN;
    return SEASON_WINTER;
}

const char* season_name(int season) {
    static const char* names[4] = { "wiosna", "lato", "jesień", "zima" };
    return names[season & 3];
}

const char* month_name(int month) {
    static const char* names[12] = { "stycznia", "lutego", "marca", "kwietnia", "maja", "czerwca",
                                     "lipca", "sierpnia", "września", "października", "listopada", "grudnia" };
    return (month >= 1 && month <= 12) ? names[month - 1] : "?";
}

void calendar_draw() {
    DateTime real, game;
    clock_now(&real);
    game_date(&game);
    char line[48];
    int x = screen_width - 260;         // Tabliczka trzyma się prawej krawędzi ekranu
    fill_rect(x, 30, 250, 40, 20, 20, 40);
    ksnprintf(line, sizeof(line), "%d %s %d, %s", game.day, month_name(game.month), game.year, season_name(season_now()));
    draw_text(x + 8, 34, line, 255, 215, 0);
    ksnprintf(line, sizeof(line), "zegar: %04d-%02d-%02d %02d:%02d:%02d", real.year, real.month, real.day, real.hour, real.minute, real.second);
    draw_text(x + 8, 52, line, 200, 200, 220);
}

void calendar_report() {
    DateTime real, game, chip;
    clock_now(&real);
    game_date(&game);
    kprintf("[%u] Kalendarz: czas systemowy %04d-%02d-%02d %02d:%02d:%02d (start + %u s)\n", global_ticks,
            real.year, real.month, real.day, real.hour, real.minute, real.second, (global_ticks - boot_tick) / 100);
    if (rtc_read(&chip)) {
        kprintf("      układ RTC teraz: %04d-%02d-%02d %02d:%02d:%02d\n", chip.year, chip.month, chip.day, chip.hour, chip.minute, chip.second);
    }
    kprintf("      w świecie gry: %d %s %d, %s\n", game.day, month_name(game.month), game.year, season_name(season_now()));
}
