// --- PLIK: src/boot.c ---
// List Polecający: dwie drogi startu sprowadzamy do jednego formatu (include/boot.h).

#include "kprintf.h"
#include "vmm.h"
#include "bootinfo.h"

BootInfo boot_info;

static void copy_text(char* destination, unsigned int size, const char* source) {
    unsigned int i = 0;
    while (source[i] != 0 && i < size - 1) { destination[i] = source[i]; i++; }
    destination[i] = 0;
}

// Z opisu modułu wycina nazwę pliku: ostatnie słowo, bez katalogów
static const char* last_word(const char* text) {
    const char* start = text;
    for (const char* p = text; *p != 0; p++) {
        if ((*p == '/' || *p == ' ') && p[1] != 0) start = p + 1;
    }
    return start;
}

// DROGA PIERWSZA: GRUB. Wszystkie adresy w strukturze Multiboot są FIZYCZNE i 32-bitowe;
// czytamy je przez okno jądra (P2V). Po przepisaniu struktury GRUB-a nie są nam już potrzebne.
int boot_from_multiboot(const MultibootInfo* mbi) {
    // Kod startowy odwzorował pierwszy gigabajt pamięci. GRUB trzyma swoje struktury nisko,
    // ale wolimy to sprawdzić, niż zgadywać.
    if (V2P(mbi) >= 0x40000000 - sizeof(MultibootInfo)) {
        kprintf("BŁĄD: informacje od programu rozruchowego leżą powyżej 1 GB\n");
        return 0;
    }
    if (!(mbi->flags & MBI_FLAG_FRAMEBUFFER) || mbi->framebuffer_type != 1) {
        kprintf("BŁĄD: program rozruchowy nie ustawił trybu graficznego RGB\n");
        return 0;
    }
    if (!(mbi->flags & MBI_FLAG_MMAP)) {
        kprintf("BŁĄD: program rozruchowy nie podał mapy pamięci\n");
        return 0;
    }

    boot_info.magic = BOOT_INFO_MAGIC;
    copy_text(boot_info.loader_name, sizeof(boot_info.loader_name),
              (mbi->flags & MBI_FLAG_LOADER_NAME) ? (const char*)P2V(mbi->boot_loader_name) : "nieznany (Multiboot)");
    copy_text(boot_info.cmdline, sizeof(boot_info.cmdline),
              (mbi->flags & MBI_FLAG_CMDLINE) ? (const char*)P2V(mbi->cmdline) : "");

    boot_info.framebuffer = mbi->framebuffer_addr;
    boot_info.width = mbi->framebuffer_width;
    boot_info.height = mbi->framebuffer_height;
    boot_info.pitch = mbi->framebuffer_pitch;
    boot_info.bits_per_pixel = mbi->framebuffer_bpp;
    boot_info.red_position = mbi->color_info[0];   boot_info.red_size = mbi->color_info[1];
    boot_info.green_position = mbi->color_info[2]; boot_info.green_size = mbi->color_info[3];
    boot_info.blue_position = mbi->color_info[4];  boot_info.blue_size = mbi->color_info[5];

    boot_info.acpi_rsdp = 0;        // Multiboot 1 nie zna ACPI: wskaźnika poszukamy w pamięci BIOS-u

    // Mapa pamięci. Wpisy Multiboot mają zmienną długość (pole size); typ 1 to wolny RAM,
    // typ 3 to tablice ACPI, wszystko inne traktujemy jako zarezerwowane.
    boot_info.region_count = 0;
    for (unsigned int offset = 0; offset < mbi->mmap_length; ) {
        const MultibootMmapEntry* entry = (const MultibootMmapEntry*)P2V(mbi->mmap_addr + offset);
        if (boot_info.region_count < BOOT_MAX_REGIONS) {
            BootMemoryRegion* region = &boot_info.regions[boot_info.region_count++];
            region->base = entry->base;
            region->length = entry->length;
            region->type = entry->type == 1 ? BOOT_MEMORY_FREE : entry->type == 3 ? BOOT_MEMORY_ACPI : BOOT_MEMORY_RESERVED;
        }
        offset += entry->size + (unsigned int)sizeof(entry->size);
    }

    // Moduły. GRUB kładzie je w pamięci, którą mapa opisuje jako WOLNĄ - o ich rezerwację
    // zadba zarządca ramek (pmm.c), bo tylko z tego spisu wiadomo, gdzie leżą.
    boot_info.module_count = 0;
    if ((mbi->flags & MBI_FLAG_MODS) && mbi->mods_count > 0) {
        const MultibootModule* list = (const MultibootModule*)P2V(mbi->mods_addr);
        for (unsigned int i = 0; i < mbi->mods_count && boot_info.module_count < BOOT_MAX_MODULES; i++) {
            BootModule* module = &boot_info.modules[boot_info.module_count++];
            module->start = list[i].mod_start;
            module->size = list[i].mod_end - list[i].mod_start;
            copy_text(module->name, sizeof(module->name), last_word((const char*)P2V(list[i].string)));
        }
    }
    return 1;
}

// DROGA DRUGA: nasz program ładujący. List jest już w naszym formacie - sprawdzamy pieczęć
// i przepisujemy go do pamięci jądra (oryginał leży w pamięci, której nie chcemy pilnować).
int boot_from_loader(const BootInfo* info) {
    if (info->magic != BOOT_INFO_MAGIC || info->region_count > BOOT_MAX_REGIONS || info->module_count > BOOT_MAX_MODULES) {
        kprintf("BŁĄD: list od programu ładującego ma złą pieczęć albo niemożliwe liczby\n");
        return 0;
    }
    const unsigned char* source = (const unsigned char*)info;
    unsigned char* destination = (unsigned char*)&boot_info;
    for (unsigned int i = 0; i < sizeof(BootInfo); i++) destination[i] = source[i];
    // Napisy przyszły z zewnątrz: pilnujemy, żeby na pewno kończyły się zerem
    boot_info.loader_name[sizeof(boot_info.loader_name) - 1] = 0;
    boot_info.cmdline[sizeof(boot_info.cmdline) - 1] = 0;
    boot_info.firmware_vendor[sizeof(boot_info.firmware_vendor) - 1] = 0;
    for (unsigned int i = 0; i < boot_info.module_count; i++) boot_info.modules[i].name[sizeof(boot_info.modules[i].name) - 1] = 0;
    return 1;
}

const char* boot_memory_type_name(unsigned int type) {
    switch (type) {
        case BOOT_MEMORY_FREE:     return "wolna";
        case BOOT_MEMORY_ACPI:     return "tablice ACPI";
        case BOOT_MEMORY_LOADER:   return "jądro i moduły";
        case BOOT_MEMORY_FIRMWARE: return "firmware";
        case BOOT_MEMORY_DEVICE:   return "urządzenia";
        default:                   return "zarezerwowana";
    }
}
