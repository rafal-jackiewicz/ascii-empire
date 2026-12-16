// --- PLIK: src/modules.c ---
// Moduły Multiboot. Linia "module /boot/programs/wedrowiec.elf wedrowiec" w grub.cfg każe GRUB-owi
// wczytać plik do pamięci i podać jądru, gdzie go położył. To najprostszy sposób, by jądro
// bez własnego systemu plików dostało do ręki dodatkowe pliki.

#include "kprintf.h"
#include "vmm.h"
#include "modules.h"
#include "bootinfo.h"

static Module modules[BOOT_MAX_MODULES];
static int module_count = 0;

// Programy tracą rozszerzenie ".elf" (uruchamiamy je po samej nazwie, jak dotąd);
// pozostałe pliki - obrazki, czcionki - zachowują swoje, bo po nim poznajemy, czym są.
static void copy_name(const char* source, char* name, int size) {
    int i = 0;
    while (source[i] != 0 && source[i] != ' ' && i < size - 1) {
        name[i] = source[i];
        i++;
    }
    name[i] = 0;
    if (i > 4 && name[i - 4] == '.' && name[i - 3] == 'e' && name[i - 2] == 'l' && name[i - 1] == 'f') name[i - 4] = 0;
}

void modules_init() {
    if (boot_info.module_count == 0) {
        kprintf("Moduły: brak (program rozruchowy nie wczytał żadnego pliku)\n");
        return;
    }
    kprintf("Moduły wczytane przez program rozruchowy:\n");
    for (unsigned int i = 0; i < boot_info.module_count; i++) {
        Module* module = &modules[module_count++];
        copy_name(boot_info.modules[i].name, module->name, sizeof(module->name));
        // Plik leży pod adresem FIZYCZNYM - czytamy go przez okno jądra
        module->data = (const unsigned char*)P2V(boot_info.modules[i].start);
        module->size = (unsigned int)boot_info.modules[i].size;
        kprintf("  %-14s %7u bajtów pod adresem fizycznym %p\n", module->name, module->size, (void*)boot_info.modules[i].start);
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
