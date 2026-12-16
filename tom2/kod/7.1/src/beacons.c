// --- PLIK: src/beacons.c ---
// Wieże sygnałowe: każdą obsługuje osobny wątek, każda miga we własnym rytmie

#include "timer.h"
#include "font.h"
#include "map.h"
#include "task.h"
#include "beacons.h"

typedef struct {
    int x, y;                   // Pole mapy, na którym stoi wieża
    int period;                 // Co ile tyknięć zegara zmienia stan
    int r, g, b;                // Kolor światła
    volatile int lit;           // 1 = świeci. Zmienia wątek wieży, czyta pętla gry.
} Beacon;

static Beacon beacons[3] = {
    { 0, 0,  15,   0, 255, 255, 0 },    // Szybka, turkusowa: zmiana co 150 ms
    { 0, 0,  50, 255, 255, 255, 0 },    // Średnia, biała: co pół sekundy
    { 0, 0, 120, 255,   0, 255, 0 },    // Wolna, purpurowa: co 1,2 sekundy
};

// Funkcja wątku. Wszystkie trzy wątki wykonują TEN SAM kod - różni je tylko argument.
static void beacon_thread(void* arg) {
    Beacon* beacon = (Beacon*)arg;
    while (1) {
        beacon->lit = !beacon->lit;

        // Czekamy na swoją porę, za każdym obrotem oddając procesor innym
        unsigned int wake_tick = global_ticks + beacon->period;
        while (global_ticks < wake_tick) {
            task_yield();
        }
    }
}

void beacons_start(int capital_x, int capital_y) {
    static const char* names[3] = { "wieża szybka", "wieża średnia", "wieża wolna" };
    for (int i = 0; i < 3; i++) {
        beacons[i].x = capital_x - 3 + i * 3;       // Trzy wieże w rzędzie, na północ od Stolicy
        beacons[i].y = capital_y - 3;
        task_create(names[i], beacon_thread, &beacons[i]);
    }
}

void beacons_draw() {
    for (int i = 0; i < 3; i++) {
        draw_symbol_on_tile(beacons[i].x, beacons[i].y, font_Tower, 190, 190, 200);
        if (beacons[i].lit) {
            draw_symbol_on_tile(beacons[i].x, beacons[i].y, font_Flame, beacons[i].r, beacons[i].g, beacons[i].b);
        }
    }
}
