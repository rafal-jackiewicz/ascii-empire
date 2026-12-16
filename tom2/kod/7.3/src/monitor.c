// --- PLIK: src/monitor.c ---
// Monitor wątków: mała tabelka w lewym górnym rogu ekranu

#include "screen.h"
#include "text.h"
#include "kprintf.h"
#include "task.h"

#define PANEL_X 8
#define PANEL_Y 32
#define PANEL_ROWS 12

void draw_task_panel() {
    static const char* state_names[] = { "gotowy", "DZIAŁA", "martwy", "śpi" };
    TaskInfo tasks[PANEL_ROWS];
    int count = task_snapshot(tasks, PANEL_ROWS);

    fill_rect(PANEL_X, PANEL_Y, 296, 20 + count * 16, 20, 20, 40);
    draw_text(PANEL_X + 8, PANEL_Y + 2, "nr wątek          stan    procesor", 255, 215, 0);
    for (int i = 0; i < count; i++) {
        char line[48];
        ksnprintf(line, sizeof(line), "%2u %-14s %-7s %6u%%", tasks[i].id, tasks[i].name,
                  state_names[tasks[i].state], tasks[i].cpu_percent);
        draw_text(PANEL_X + 8, PANEL_Y + 18 + i * 16, line, 255, 255, 255);
    }
}
