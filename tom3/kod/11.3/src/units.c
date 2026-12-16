// --- PLIK: src/units.c ---
// Armia: setki wojowników rekrutowanych i ginących bez szukania miejsca na stercie

#include "kprintf.h"
#include "timer.h"
#include "font.h"
#include "map.h"
#include "tiles.h"
#include "slab.h"
#include "units.h"

static SlabCache* unit_cache = 0;   // Koszary: same obiekty typu Unit
static Unit* army = 0;              // Początek listy jednostek

// Generator liczb pseudolosowych (xorshift, ten sam co w teście sterty)
static unsigned int random_state = 88172645u;
unsigned int random_number() {
    random_state ^= random_state << 13;
    random_state ^= random_state >> 17;
    random_state ^= random_state << 5;
    return random_state;
}

void units_init() {
    unit_cache = slab_cache_create("jednostki", sizeof(Unit));
}

Unit* unit_recruit(int x, int y) {
    Unit* unit = (Unit*)slab_alloc(unit_cache);
    if (unit == 0) return 0;

    // Prycza z koszar zawiera śmieci po poprzednim lokatorze - wypełniamy KAŻDE pole
    unit->x = x;
    unit->y = y;
    unit->symbol_bitmap = font_S;
    unit->next = army;
    army = unit;
    return unit;
}

void units_recruit_horde(int count, int center_x, int center_y) {
    int recruited = 0;
    // Losujemy pola w kwadracie 31x31 wokół środka; na ocean i w góry nikogo nie stawiamy
    for (int attempt = 0; attempt < count * 20 && recruited < count; attempt++) {
        int x = center_x - 15 + (int)(random_number() % 31);
        int y = center_y - 15 + (int)(random_number() % 31);
        if (!is_walkable(x, y)) continue;
        if (unit_recruit(x, y) == 0) break;
        recruited++;
    }
    kprintf("[%u] Pobór: %d nowych wojowników, armia liczy %u\n", global_ticks, recruited, units_count());
    slab_report();
}

void units_disband() {
    unsigned int released = 0;
    while (army != 0) {
        Unit* next = army->next;
        slab_free(unit_cache, army);
        army = next;
        released++;
    }
    kprintf("[%u] Armia rozpuszczona: %u wojowników wróciło do domów\n", global_ticks, released);
    slab_report();
}

void units_wander() {
    static const int step_x[4] = { 0, 0, -1, 1 };
    static const int step_y[4] = { -1, 1, 0, 0 };
    for (Unit* unit = army; unit != 0; unit = unit->next) {
        unsigned int dice = random_number() % 8;
        if (dice >= 4) continue;                    // W połowie przypadków wojownik stoi
        int x = unit->x + step_x[dice], y = unit->y + step_y[dice];
        if (is_walkable(x, y)) {
            unit->x = x;
            unit->y = y;
        }
    }
}

int units_fight_at(int x, int y) {
    Unit** link = &army;                // Wskaźnik na pole, w którym zapisany jest adres bieżącej jednostki
    while (*link != 0) {
        Unit* unit = *link;
        int dx = unit->x > x ? unit->x - x : x - unit->x;
        int dy = unit->y > y ? unit->y - y : y - unit->y;
        if (dx + dy <= 1) {
            *link = unit->next;         // Wypinamy poległego z listy...
            slab_free(unit_cache, unit); // ...i zwalniamy jego pryczę
            return 1;
        }
        link = &unit->next;
    }
    return 0;
}

void units_draw() {
    for (Unit* unit = army; unit != 0; unit = unit->next) {
        draw_object_on_tile(unit->x, unit->y, SPRITE_WARRIOR, 0, unit->symbol_bitmap, 255, 100, 50);
    }
}

unsigned int units_count()      { return slab_used_objects(unit_cache); }
unsigned int units_page_count() { return slab_page_count(unit_cache); }
