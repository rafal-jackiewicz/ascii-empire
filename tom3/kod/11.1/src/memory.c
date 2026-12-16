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

        // Adresy w mapie pamięci zawsze były 64-bitowe - to jądro 32-bitowe ucinało je na 4 GB
        unsigned long long end = entry->base + entry->length;
        kprintf("  %012llx - %012llx  %9llu KB  %s\n", entry->base, end - 1,
                (end - entry->base) / 1024, entry->type == 1 ? "wolna" : "zarezerwowana");
        if (entry->type == 1) total_ram_kb += (unsigned int)((end - entry->base) / 1024);

        // Wpisy mogą mieć różną długość: pole 'size' mówi, ile bajtów ma reszta wpisu
        offset += entry->size + sizeof(entry->size);
    }

    kprintf("Razem wolnej pamięci RAM: %u KB (%u MB)\n", total_ram_kb, total_ram_kb / 1024);
    return 1;
}
