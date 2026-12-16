// --- PLIK: src/enemies.c ---
// Najeźdźcy. Każdy Barbarzyńca co pół sekundy robi krok w stronę Stolicy; drogę wyznacza
// algorytm A*. To kosztowne obliczenie można wykonać na dwa sposoby:
//   - w pętli gry (jak dotąd): gra czeka, aż wszyscy "pomyślą",
//   - w osobnym wątku: myśliciel liczy w tle i zostawia Barbarzyńcom gotowe kroki.

#include "io.h"
#include "sync.h"
#include "kprintf.h"
#include "timer.h"
#include "sound.h"
#include "font.h"
#include "map.h"
#include "tiles.h"
#include "audio.h"
#include "astar.h"
#include "units.h"
#include "task.h"
#include "game.h"
#include "enemies.h"

typedef struct {
    int active;                 // 1 = ten Barbarzyńca istnieje
    int x, y;                   // Gdzie stoi (pole mapy)
    int home_x, home_y;         // Skąd przyszedł - tam wraca po porażce lub po dotarciu do celu
    int step_x, step_y;         // Następny krok wyliczony przez myśliciela...
    volatile int has_step;      // ...i znacznik, że krok jest gotowy do odebrania
} Enemy;

static Enemy enemies[MAX_ENEMIES];
static Mutex enemies_mutex;                     // Kto zmienia tablicę Barbarzyńców, ten trzyma muteks
static volatile int ai_threaded = 1;            // Tryb pracy: 1 = wątek, 0 = pętla gry
static volatile unsigned int last_round_ms = 0;

int ai_is_threaded()        { return ai_threaded; }
unsigned int ai_round_ms()  { return last_round_ms; }

void ai_toggle_mode() {
    ai_threaded = !ai_threaded;
    kprintf("[%u] Sztuczna inteligencja: A* liczy teraz %s\n", global_ticks,
            ai_threaded ? "osobny wątek" : "pętla gry");
}

static void send_home(Enemy* enemy) {
    enemy->x = enemy->home_x;
    enemy->y = enemy->home_y;
    enemy->has_step = 0;        // Krok wyliczony dla starej pozycji jest już nieważny
}

// WĄTEK "MYŚLICIEL"
// Dla każdego Barbarzyńcy, który nie ma gotowego kroku, wylicza drogę i zostawia mu pierwszy krok.
static void thinker_thread(void* arg) {
    (void)arg;
    while (1) {
        if (!ai_threaded) {         // W trybie "pętla gry" myśliciel ma wolne
            sleep(10);
            continue;
        }

        unsigned long long start = read_cycle_counter();
        for (int i = 0; i < MAX_ENEMIES; i++) {
            Enemy* enemy = &enemies[i];
            if (!enemy->active || enemy->has_step) continue;

            // Zapamiętujemy, skąd liczymy. Obliczenie potrwa - a pętla gry może w tym czasie
            // przenieść Barbarzyńcę (na przykład odesłać go do domu po przegranej walce).
            int from_x = enemy->x, from_y = enemy->y;
            int next_x, next_y;
            if (!find_path_astar(from_x, from_y, CAPITAL_X, CAPITAL_Y, &next_x, &next_y)) continue;

            // Wynik oddajemy tylko wtedy, gdy Barbarzyńca nadal stoi tam, skąd liczyliśmy.
            // Sprawdzenie i zapis muszą być nierozdzielne - bierzemy muteks. Zauważ, CZEGO
            // nie robimy pod muteksem: samego obliczenia. Trzymany przez pół sekundy muteks
            // zatrzymałby pętlę gry dokładnie tak, jak A* liczony w niej samej.
            mutex_lock(&enemies_mutex);
            if (enemy->x == from_x && enemy->y == from_y) {
                enemy->step_x = next_x;
                enemy->step_y = next_y;
                enemy->has_step = 1;
            }
            mutex_unlock(&enemies_mutex);
        }
        last_round_ms = stopwatch_ms(start);

        sleep(5);                   // 50 ms odpoczynku: nie ma sensu liczyć częściej, niż ktoś chodzi
    }
}

void enemies_init() {
    mutex_init(&enemies_mutex, "barbarzyńcy");
    for (int i = 0; i < MAX_ENEMIES; i++) enemies[i].active = 0;

    enemies[0].active = 1;
    enemies[0].home_x = ENEMY_START_X;
    enemies[0].home_y = ENEMY_START_Y;
    send_home(&enemies[0]);

    // Myśliciel nie musi już tłoczyć się na procesorze 0 razem z pętlą gry
    Task* thinker = task_create("myśliciel", thinker_thread, 0);
    if (thinker != 0) task_set_cpu(thinker, CPU_ANY);
}

// NAJAZD (klawisz J): nowi Barbarzyńcy pojawiają się daleko, 60-110 pól od Stolicy.
// Długa droga to dużo pracy dla A* - a jeśli ktoś wyląduje na innym lądzie, A* przeszuka
// tysiące pól, zanim się podda. Właśnie takiego obciążenia potrzebujemy do testu.
void enemies_invade() {
    int added = 0;
    mutex_lock(&enemies_mutex);
    for (int i = 0; i < MAX_ENEMIES; i++) {
        if (enemies[i].active) continue;
        for (int attempt = 0; attempt < 200; attempt++) {
            int dx = (int)(random_number() % 221) - 110, dy = (int)(random_number() % 221) - 110;
            int far_enough = (dx >= 60 || dx <= -60 || dy >= 60 || dy <= -60);
            if (!far_enough || !is_walkable(CAPITAL_X + dx, CAPITAL_Y + dy)) continue;
            enemies[i].home_x = CAPITAL_X + dx;
            enemies[i].home_y = CAPITAL_Y + dy;
            send_home(&enemies[i]);
            enemies[i].active = 1;
            added++;
            break;
        }
    }
    mutex_unlock(&enemies_mutex);
    kprintf("[%u] Najazd! Przybyło %d Barbarzyńców\n", global_ticks, added);
}

void enemies_update() {
    static unsigned int last_move_tick = 0;

    mutex_lock(&enemies_mutex);         // Od tej linii myśliciel nie podmieni nam nic pod ręką

    // Walka: wojownik stojący obok Barbarzyńcy ginie razem z nim
    for (int i = 0; i < MAX_ENEMIES; i++) {
        Enemy* enemy = &enemies[i];
        if (enemy->active && units_fight_at(enemy->x, enemy->y)) {
            kprintf("[%u] Bitwa na polu (%d, %d): poległ wojownik i Barbarzyńca, armia liczy %u\n",
                    global_ticks, enemy->x, enemy->y, units_count());
            sound_effect(SOUND_SWORD, 300, 5);
            send_home(enemy);
        }
    }

    // Ruch: raz na pół sekundy
    if (global_ticks - last_move_tick < 50) {
        mutex_unlock(&enemies_mutex);
        return;
    }
    last_move_tick = global_ticks;

    unsigned long long start = read_cycle_counter();
    for (int i = 0; i < MAX_ENEMIES; i++) {
        Enemy* enemy = &enemies[i];
        if (!enemy->active) continue;

        if (calculate_heuristic(enemy->x, enemy->y, CAPITAL_X, CAPITAL_Y) < 20) {
            // Barbarzyńca dobił do bram Stolicy! Ostrzegawczy pomruk i powrót na start.
            kprintf("[%u] Barbarzyńca dotarł do Stolicy!\n", global_ticks);
            beep(200, 30);
            send_home(enemy);
            continue;
        }

        if (ai_threaded) {
            // Tryb "wątek": bierzemy krok, jeśli myśliciel zdążył go przygotować.
            // Jeśli nie zdążył - trudno, Barbarzyńca postoi; gra nie czeka.
            if (enemy->has_step) {
                enemy->x = enemy->step_x;
                enemy->y = enemy->step_y;
                enemy->has_step = 0;
            }
        } else {
            // Tryb "pętla gry": liczymy tu i teraz, a cała gra czeka na wynik
            int next_x, next_y;
            if (find_path_astar(enemy->x, enemy->y, CAPITAL_X, CAPITAL_Y, &next_x, &next_y)) {
                enemy->x = next_x;
                enemy->y = next_y;
            }
        }
    }
    if (!ai_threaded) last_round_ms = stopwatch_ms(start);
    mutex_unlock(&enemies_mutex);
}

void enemies_draw() {
    for (int i = 0; i < MAX_ENEMIES; i++) {
        if (enemies[i].active) {
            draw_object_on_tile(enemies[i].x, enemies[i].y, SPRITE_BARBARIAN, 0, font_Enemy, 255, 0, 0);
        }
    }
}
