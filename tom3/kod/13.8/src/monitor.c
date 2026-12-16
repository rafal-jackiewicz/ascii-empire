// --- PLIK: src/monitor.c ---
// Monitor wątków (mała tabelka w lewym górnym rogu ekranu) i komunikaty dla gracza

#include "screen.h"
#include "text.h"
#include "kprintf.h"
#include "task.h"
#include "cpu.h"
#include "timer.h"
#include "sync.h"
#include "monitor.h"

#define PANEL_ROWS 40       // Do rozdziału 12.6 było mniej; dwanaście procesorów to dwanaście wątków bezczynności

// Rysuje tabelkę wątków od punktu (x, y); zwraca jej wysokość w pikselach.
// Od rozdziału 5.3 tabelka mieszka w oknie "Wątki", więc sama nie maluje już tła.
int draw_task_panel(int x, int y) {
    static const char* state_names[] = { "gotowy", "DZIAŁA", "martwy", "śpi", "czeka" };
    TaskInfo tasks[PANEL_ROWS];
    int count = task_snapshot(tasks, PANEL_ROWS);

    draw_text(x + 8, y + 2, "nr wątek          stan    procesor rdz", 255, 215, 0);
    unsigned int idle_percent[MAX_CPUS];
    for (int c = 0; c < MAX_CPUS; c++) idle_percent[c] = 0;
    for (int i = 0; i < count; i++) {
        char line[56], where[4];
        // Kolumna "rdz": na którym procesorze wątek pracuje; gwiazdka = wolno mu pracować na dowolnym
        ksnprintf(where, sizeof(where), "%d%s", tasks[i].on_cpu, tasks[i].cpu == CPU_ANY ? "*" : "");
        ksnprintf(line, sizeof(line), "%2u %-14s %-7s %6u%%  %s", tasks[i].id, tasks[i].name,
                  state_names[tasks[i].state], tasks[i].cpu_percent, where);
        draw_text(x + 8, y + 18 + i * 16, line, 255, 255, 255);
        if (tasks[i].is_idle && tasks[i].cpu >= 0 && tasks[i].cpu < MAX_CPUS) idle_percent[tasks[i].cpu] = tasks[i].cpu_percent;
    }
    // Obciążenie każdego procesora = 100% minus czas spędzony w jego wątku bezczynności.
    // Cztery procesory na wiersz: przy dwunastu (rozdział 13.1) jeden wiersz nie mieścił się w oknie.
    int rows = 0;
    for (unsigned int first = 0; first < cpus_online && first < MAX_CPUS; first += 4, rows++) {
        char load[64];
        int length = ksnprintf(load, sizeof(load), first == 0 ? "obciążenie:" : "           ");
        for (unsigned int c = first; c < first + 4 && c < cpus_online && c < MAX_CPUS; c++) {
            length += ksnprintf(load + length, sizeof(load) - length, " %u:%u%%", c, 100 - (idle_percent[c] > 100 ? 100 : idle_percent[c]));
        }
        draw_text(x + 8, y + 22 + count * 16 + rows * 16, load, 120, 220, 140);
    }
    return 24 + count * 16 + rows * 16;
}

// KOMUNIKAT DLA GRACZA
// Pisze go dowolny wątek, a rysuje pętla gry - więc treść i termin ważności
// podmieniamy pod blokadą, żeby gra nie narysowała połowy starego napisu
// sklejonej z połową nowego.
static Spinlock message_lock = SPINLOCK_INIT;
static char message_text[112];
static unsigned int message_until = 0;

void game_message(const char* format, ...) {
    char text[112];
    va_list args;
    va_start(args, format);
    kvsnprintf(text, sizeof(text), format, args);
    va_end(args);

    spin_lock(&message_lock);
    for (unsigned int i = 0; i < sizeof(text); i++) message_text[i] = text[i];
    message_until = global_ticks + 800;
    spin_unlock(&message_lock);
}

void draw_game_message() {
    char text[112];
    spin_lock(&message_lock);
    int visible = (int)(message_until - global_ticks) > 0;
    for (unsigned int i = 0; i < sizeof(text); i++) text[i] = message_text[i];
    spin_unlock(&message_lock);
    if (!visible) return;

    // Szerokość napisu w znakach (polskie litery to dwa bajty - drugiego nie liczymy)
    int length = 0;
    for (const char* c = text; *c != 0; c++) {
        if (((unsigned char)*c & 0xC0) != 0x80) length++;
    }
    int x = (screen_width - length * 8) / 2;
    fill_rect(x - 12, 4, length * 8 + 24, 24, 20, 20, 40);
    draw_text(x, 8, text, 255, 215, 0);
}
