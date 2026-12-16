// --- PLIK: src/memory.c ---
// Spis Ziem: mapa pamięci fizycznej z Listu Polecającego

#include "kprintf.h"
#include "bootinfo.h"
#include "memory.h"

unsigned int total_ram_kb = 0;

void memory_map_report() {
    kprintf("Mapa pamięci (%u obszarów):\n", boot_info.region_count);
    total_ram_kb = 0;
    for (unsigned int i = 0; i < boot_info.region_count; i++) {
        const BootMemoryRegion* region = &boot_info.regions[i];
        unsigned long long end = region->base + region->length;
        // Mapa od UEFI bywa długa (setki obszarów). Wypisujemy pierwsze 24, liczymy wszystkie.
        if (i < 24) {
            kprintf("  %012llx - %012llx  %9llu KB  %s\n", region->base, end - 1, region->length / 1024,
                    boot_memory_type_name(region->type));
        } else if (i == 24) {
            kprintf("  ... i jeszcze %u obszarów\n", boot_info.region_count - 24);
        }
        if (region->type == BOOT_MEMORY_FREE) total_ram_kb += (unsigned int)(region->length / 1024);
    }
    kprintf("Razem wolnej pamięci RAM: %u KB (%u MB)\n", total_ram_kb, total_ram_kb / 1024);
}
