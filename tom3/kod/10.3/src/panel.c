// --- PLIK: src/panel.c ---
// Panel boczny. Do tej pory wiadomości o grze tłoczyły się w jednej linii paska stanu, a skarbiec
// był rzędem monet w rogu. Mamy już dużą czcionkę i obrazki - wreszcie można napisać "Złoto: 150".

#include "lobby.h"
#include "kprintf.h"
#include "screen.h"
#include "text.h"
#include "map.h"
#include "tiles.h"
#include "rtc.h"
#include "game.h"
#include "units.h"
#include "economy.h"
#include "process.h"
#include "panel.h"

int panel_x() { return screen_width - PANEL_WIDTH; }

// Jedna linia "obrazek + napis"; zwraca współrzędną y następnej linii
static int line_with_icon(int x, int y, int sprite, const char* text) {
    if (tiles_active() && sprite >= 0) tiles_draw_sprite(sprite, x, y, 0, 0, 0, 0);
    draw_text(x + 24, y, text, 255, 255, 255);
    return y + 22;
}

void panel_draw() {
    int x = panel_x(), height = view_pixels_y;
    fill_rect(x, 0, PANEL_WIDTH, height, 20, 20, 40);
    fill_rect(x, 0, 2, height, 255, 215, 0);                   // Złota krawędź od strony mapy

    char text[64];
    int left = x + 12, y = 10;

    // Tytuł i numer tury dużą czcionką, wyśrodkowane w panelu
    const char* title = "ASCII Empire";
    draw_text_font(font_big, x + (PANEL_WIDTH - text_width(font_big, title)) / 2, y, title, 255, 215, 0);
    y += font_big->height + 6;
    ksnprintf(text, sizeof(text), "Tura %u", game_turn());
    draw_text_font(font_big, x + (PANEL_WIDTH - text_width(font_big, text)) / 2, y, text, 120, 220, 140);
    y += font_big->height + 10;

    // Kalendarz gry i prawdziwy zegar
    DateTime game, real;
    game_date(&game);
    clock_now(&real);
    ksnprintf(text, sizeof(text), "%d %s %d", game.day, month_name(game.month), game.year);
    draw_text(left, y, text, 255, 255, 255); y += 18;
    ksnprintf(text, sizeof(text), "pora roku: %s", season_name(season_now()));
    draw_text(left, y, text, 200, 200, 220); y += 18;
    ksnprintf(text, sizeof(text), "zegar: %02d:%02d:%02d", real.hour, real.minute, real.second);
    draw_text(left, y, text, 200, 200, 220); y += 28;

    // Gospodarka i wojsko
    ksnprintf(text, sizeof(text), "Złoto: %d", gold);
    y = line_with_icon(left, y, SPRITE_COIN, text);
    ksnprintf(text, sizeof(text), "Ruda: %d z %d", economy_ore_in_store(), STORE_CAPACITY);
    y = line_with_icon(left, y, SPRITE_TOWER, text);
    ksnprintf(text, sizeof(text), "Armia: %u", units_count());
    y = line_with_icon(left, y, SPRITE_WARRIOR, text);
    ksnprintf(text, sizeof(text), "Programy: %u", process_count());
    y = line_with_icon(left, y, SPRITE_EMISSARY, text);
    ksnprintf(text, sizeof(text), "Ich osady: %u", process_total_settlements());
    y = line_with_icon(left, y, SPRITE_SETTLEMENT, text);
    ksnprintf(text, sizeof(text), "Gracze w sieci: %d", lobby_count());
    y = line_with_icon(left, y, SPRITE_NETWORK, text);

    // Miniatura świata przy dolnej krawędzi panelu (rysuje ją map.c - zna teren)
    draw_minimap();
}
