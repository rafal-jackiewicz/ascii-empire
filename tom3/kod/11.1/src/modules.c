// --- PLIK: src/modules.c ---
// Moduły Multiboot. Linia "module /boot/programs/wedrowiec.elf wedrowiec" w grub.cfg każe GRUB-owi
// wczytać plik do pamięci i podać jądru, gdzie go położył. To najprostszy sposób, by jądro
// bez własnego systemu plików dostało do ręki dodatkowe pliki.

#include "kprintf.h"
#include "vmm.h"
#include "modules.h"

#define MAX_MODULES 32          // Programy, a od tomu 3 także obrazki i czcionki
static Module modules[MAX_MODULES];
static int module_count = 0;

// Z opisu modułu wycina nazwę pliku: ostatnie słowo, bez katalogów.
// GRUB podaje jako opis to, co w grub.cfg stoi ZA nazwą pliku (u nas: samą nazwę),
// ale inne programy rozruchowe potrafią dołączyć też ścieżkę - obsługujemy oba przypadki.
// Programy tracą przy tym rozszerzenie ".elf" (uruchamiamy je po samej nazwie, jak dotąd);
// pozostałe pliki - obrazki, czcionki - zachowują swoje, bo po nim poznajemy, czym są.
static void extract_name(const char* text, char* name, int size) {
    const char* start = text;
    for (const char* p = text; *p != 0; p++) {
        if ((*p == '/' || *p == ' ') && p[1] != 0) start = p + 1;
    }
    int i = 0;
    while (start[i] != 0 && start[i] != ' ' && i < size - 1) {
        name[i] = start[i];
        i++;
    }
    name[i] = 0;
    if (i > 4 && name[i - 4] == '.' && name[i - 3] == 'e' && name[i - 2] == 'l' && name[i - 1] == 'f') name[i - 4] = 0;
}

void modules_init(MultibootInfo* mbi) {
    if (!(mbi->flags & MBI_FLAG_MODS) || mbi->mods_count == 0) {
        kprintf("Moduły: brak (GRUB nie wczytał żadnego programu)\n");
        return;
    }

    // Tablica opisów leży pod adresem FIZYCZNYM podanym przez GRUB - czytamy przez okno jądra
    MultibootModule* list = (MultibootModule*)P2V(mbi->mods_addr);
    kprintf("Moduły wczytane przez GRUB:\n");
    for (unsigned int i = 0; i < mbi->mods_count && module_count < MAX_MODULES; i++) {
        Module* module = &modules[module_count++];
        extract_name((const char*)P2V(list[i].string), module->name, sizeof(module->name));
        module->data = (const unsigned char*)P2V(list[i].mod_start);
        module->size = list[i].mod_end - list[i].mod_start;
        kprintf("  %-12s %6u bajtów pod adresem fizycznym 0x%08x\n", module->name, module->size, list[i].mod_start);
    }
}

const Module* module_find(const char* name) {
    for (int i = 0; i < module_count; i++) {
        const char* a = modules[i].name;
        const char* b = name;
        while (*a != 0 && *a == *b) { a++; b++; }
        if (*a == 0 && *b == 0) return &modules[i];
    }
    return 0;
}

// Moduł o podanym numerze (do wyliczania zawartości "katalogu" modułów); 0 = nie ma tylu
const Module* module_at(int index) {
    if (index < 0 || index >= module_count) return 0;
    return &modules[index];
}
