// --- PLIK: src/memory.c ---
// Spis Ziem: mapa pamięci fizycznej otrzymana od programu rozruchowego

#include "kprintf.h"
#include "memory.h"
#include "vmm.h"

unsigned int total_ram_kb = 0;

int memory_map_init(MultibootInfo* mbi) {
    if (!(mbi->flags & MBI_FLAG_MMAP)) {
        kprintf("Mapa pamięci: program rozruchowy jej nie podał\n");
        return 0;
    }

    unsigned int offset = 0;

    kprintf("Mapa pamięci:\n");
    while (offset < mbi->mmap_length) {
        MultibootMmapEntry* entry = (MultibootMmapEntry*)P2V(mbi->mmap_addr + offset);

        // Jądro jest 32-bitowe: pamięć powyżej 4 GB jest dla nas na razie niedostępna
        unsigned long long end = entry->base + entry->length;
        if (entry->base < 0x100000000ULL) {
            if (end > 0x100000000ULL) end = 0x100000000ULL;
            unsigned int base32 = (unsigned int)entry->base;
            unsigned int last32 = (unsigned int)(end - 1);

            kprintf("  %08x - %08x  %8u KB  %s\n", base32, last32,
                    (unsigned int)((end - entry->base) / 1024),
                    entry->type == 1 ? "wolna" : "zarezerwowana");

            if (entry->type == 1) {
                total_ram_kb += (unsigned int)((end - entry->base) / 1024);
            }
        }

        // Wpisy mogą mieć różną długość: pole 'size' mówi, ile bajtów ma reszta wpisu
        offset += entry->size + sizeof(entry->size);
    }

    if (total_ram_kb > DIRECT_MAP_LIMIT / 1024) {
        kprintf("UWAGA: jądro używa tylko pierwszych %u MB pamięci RAM\n", DIRECT_MAP_LIMIT / (1024 * 1024));
    }
    kprintf("Razem wolnej pamięci RAM: %u KB (%u MB)\n", total_ram_kb, total_ram_kb / 1024);
    return 1;
}
