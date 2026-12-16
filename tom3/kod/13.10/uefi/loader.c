// --- PLIK: uefi/loader.c ---
// Program ładujący ASCII Empire dla komputerów z UEFI. Robi to, co do tej pory robił za nas GRUB:
//   1. czyta swój plik ustawień (\ae\rozruch.txt) i pokazuje menu startowe,
//   2. wczytuje jądro (\ae\kernel.elf) pod adres fizyczny, pod który zostało zlinkowane,
//   3. wczytuje moduły - programy, obrazki, czcionki, dźwięki,
//   4. ustawia tryb graficzny,
//   5. zapisuje, gdzie leżą tablice ACPI,
//   6. pobiera mapę pamięci i ŻEGNA SIĘ z firmware (ExitBootServices),
//   7. skacze do jądra, podając mu List Polecający (struktura BootInfo z include/boot.h).
// Do kroku 6 jesteśmy gościem firmware: pamięć, pliki i ekran dostajemy od niego.
// Po kroku 6 komputer jest nasz - i nie ma już kogo poprosić o cokolwiek.

#include "efi.h"
#include "efilib.h"
#include "../include/boot.h"

#define BELOW_1GB 0x3FFFFFFFull     // Kod startowy jądra widzi na początku tylko pierwszy gigabajt pamięci

static EFI_SYSTEM_TABLE* st;
static EFI_BOOT_SERVICES* bs;
static EFI_FILE_PROTOCOL* root;     // Katalog główny partycji, z której nas uruchomiono
static BootInfo* info;

// Zatrzymanie z komunikatem: do programu ładującego nie ma po co wracać
static void fail(const char* what) {
    print("BŁĄD programu ładującego: %s\n", what);
    bs->SetWatchdogTimer(0, 0, 0, 0);
    while (1) __asm__ volatile("hlt");
}

static void copy_bytes(void* destination, const void* source, UINT64 size) {
    UINT8* d = (UINT8*)destination;
    const UINT8* s = (const UINT8*)source;
    for (UINT64 i = 0; i < size; i++) d[i] = s[i];
}

static void zero_bytes(void* destination, UINT64 size) {
    UINT8* d = (UINT8*)destination;
    for (UINT64 i = 0; i < size; i++) d[i] = 0;
}

static void copy_text(char* destination, unsigned int size, const char* source) {
    unsigned int i = 0;
    while (source[i] != 0 && i < size - 1) { destination[i] = source[i]; i++; }
    destination[i] = 0;
}

// MIEJSCE DLA JĄDRA. Jądro musi trafić pod adres 1 MB. Dopóki go tam nie ma, pilnujemy, żeby
// żaden z NASZYCH przydziałów nie wylądował w pierwszych 16 MB - inaczej sami zajęlibyśmy plac budowy.
#define KERNEL_AREA_START 0x100000ull
#define KERNEL_AREA_END   0x1000000ull

static int overlaps(UINT64 base, UINT64 bytes, UINT64 start, UINT64 end) {
    return base < end && base + bytes > start;
}

// Przydziela strony poniżej 1 GB. Wszystko, co zostawiamy jądru, musi leżeć w zasięgu jego kodu startowego.
// Przydział, który wypadł na placu budowy jądra, zostawiamy (żeby firmware nie dało nam go znowu)
// i prosimy o następny.
static void* allocate_low(UINT64 bytes) {
    for (int attempt = 0; attempt < 16; attempt++) {
        UINT64 address = BELOW_1GB;
        if (EFI_IS_ERROR(bs->AllocatePages(AllocateMaxAddress, EfiLoaderData, (bytes + 4095) / 4096, &address))) return 0;
        if (!overlaps(address, bytes, KERNEL_AREA_START, KERNEL_AREA_END)) return (void*)address;
    }
    return 0;
}

// ---------------------------------------------------------------------
// PLIKI
// ---------------------------------------------------------------------
// Otwiera katalog główny partycji, z której firmware wczytało ten program. Droga wiedzie przez
// trzy protokoły: "skąd mnie wczytano" -> "system plików na tamtym urządzeniu" -> "katalog główny".
static void open_boot_volume(EFI_HANDLE image) {
    EFI_GUID loaded_image_guid = EFI_LOADED_IMAGE_PROTOCOL_GUID;
    EFI_GUID file_system_guid = EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID;
    EFI_LOADED_IMAGE_PROTOCOL* loaded = 0;
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL* file_system = 0;
    if (EFI_IS_ERROR(bs->HandleProtocol(image, &loaded_image_guid, (void**)&loaded))) fail("nie wiem, skąd mnie wczytano");
    if (EFI_IS_ERROR(bs->HandleProtocol(loaded->DeviceHandle, &file_system_guid, (void**)&file_system))) fail("urządzenie startowe nie ma systemu plików");
    if (EFI_IS_ERROR(file_system->OpenVolume(file_system, &root))) fail("nie da się otworzyć katalogu głównego");
}

// Wczytuje cały plik z katalogu \ae do świeżo przydzielonej pamięci. Zwraca adres albo 0.
static void* read_file(const char* name, UINT64* size) {
    // Ścieżka w UEFI: znaki 16-bitowe i ukośniki wsteczne, jak w systemie DOS
    CHAR16 path[80] = { '\\', 'a', 'e', '\\' };
    int n = 4;
    for (const char* c = name; *c != 0 && n < 79; c++) path[n++] = (CHAR16)(unsigned char)*c;
    path[n] = 0;

    EFI_FILE_PROTOCOL* file = 0;
    if (EFI_IS_ERROR(root->Open(root, &file, path, EFI_FILE_MODE_READ, 0))) return 0;

    // Rozmiar pliku: usługa GetInfo wypełnia strukturę EFI_FILE_INFO (z nazwą pliku na końcu)
    EFI_GUID info_guid = EFI_FILE_INFO_GUID;
    UINT8 info_buffer[sizeof(EFI_FILE_INFO) + 256];
    UINTN info_size = sizeof(info_buffer);
    if (EFI_IS_ERROR(file->GetInfo(file, &info_guid, &info_size, info_buffer))) { file->Close(file); return 0; }
    UINT64 file_size = ((EFI_FILE_INFO*)info_buffer)->FileSize;

    void* buffer = allocate_low(file_size + 1);
    if (buffer == 0) { file->Close(file); return 0; }
    UINTN read = file_size;
    EFI_STATUS status = file->Read(file, &read, buffer);
    file->Close(file);
    if (EFI_IS_ERROR(status) || read != file_size) return 0;
    ((UINT8*)buffer)[file_size] = 0;        // Zero na końcu: plik tekstowy da się czytać jak napis
    *size = file_size;
    return buffer;
}

// ---------------------------------------------------------------------
// JĄDRO: plik ELF64 (te same nagłówki, które jądro czyta, wczytując programy użytkownika)
// ---------------------------------------------------------------------
typedef struct {
    UINT8 ident[16];
    UINT16 type, machine;
    UINT32 version;
    UINT64 entry, phoff, shoff;
    UINT32 flags;
    UINT16 ehsize, phentsize, phnum, shentsize, shnum, shstrndx;
} __attribute__((packed)) ElfHeader;

typedef struct {
    UINT32 type, flags;
    UINT64 offset, vaddr, paddr, filesz, memsz, align;
} __attribute__((packed)) ElfProgramHeader;

typedef void (__attribute__((sysv_abi)) *KernelEntry)(BootInfo* info);

// PLAN B: przeprowadzka jądra po pożegnaniu firmware (wypełnia load_kernel, wykonuje exit_boot_services)
static UINT64 move_from = 0, move_to = 0, move_bytes = 0;
static EFI_HANDLE own_image = 0;

// Czy pamięć [base, base + bytes) będzie nasza po ExitBootServices? Trzy warunki:
//   1. wszystko, co tam teraz leży, to pamięć zwykła albo "na czas startu" (usługi rozruchowe,
//      programy rozruchowe) - a nie tablice ACPI, usługi stałe czy pamięć zastrzeżona;
//   2. nie leży tam nasz własny program - kod, który będzie kopiował, nie może nadpisać sam siebie;
//   3. nie leży tam nasz stos.
// Sprawdzamy to TERAZ, póki możemy jeszcze wypisać komunikat na ekran.
static void check_can_move_later(UINT64 base, UINT64 bytes) {
    UINTN map_size = 0, key = 0, descriptor_size = 0;
    UINT32 version = 0;
    bs->GetMemoryMap(&map_size, 0, &key, &descriptor_size, &version);
    map_size += 16 * descriptor_size;
    UINT8* map = 0;
    if (EFI_IS_ERROR(bs->AllocatePool(EfiLoaderData, map_size, (void**)&map))) fail("brak pamięci na mapę pamięci");
    if (EFI_IS_ERROR(bs->GetMemoryMap(&map_size, (EFI_MEMORY_DESCRIPTOR*)map, &key, &descriptor_size, &version))) fail("firmware nie podało mapy pamięci");
    for (UINTN offset = 0; offset + descriptor_size <= map_size; offset += descriptor_size) {
        const EFI_MEMORY_DESCRIPTOR* d = (const EFI_MEMORY_DESCRIPTOR*)(map + offset);
        if (!overlaps(d->PhysicalStart, d->NumberOfPages * 4096, base, base + bytes)) continue;
        int temporary = d->Type == EfiConventionalMemory || d->Type == EfiBootServicesCode || d->Type == EfiBootServicesData ||
                        d->Type == EfiLoaderCode || d->Type == EfiLoaderData;
        print("  pod adresem %p leży %u stron pamięci rodzaju %u (%s)\n", (void*)d->PhysicalStart, (UINT32)d->NumberOfPages, d->Type,
              temporary ? "po starcie wolna" : "NIE DO RUSZENIA");
        if (!temporary) fail("pod adresem jądra leży pamięć, której firmware nie odda - na tym komputerze nie wystartujemy");
    }
    bs->FreePool(map);

    EFI_GUID loaded_image_guid = EFI_LOADED_IMAGE_PROTOCOL_GUID;
    EFI_LOADED_IMAGE_PROTOCOL* loaded = 0;
    if (!EFI_IS_ERROR(bs->HandleProtocol(own_image, &loaded_image_guid, (void**)&loaded)) && loaded != 0 &&
        overlaps((UINT64)loaded->ImageBase, loaded->ImageSize, base, base + bytes)) {
        fail("pod adresem jądra leży sam program ładujący - nie umiem przenieść jądra na własne miejsce");
    }
    UINT64 stack_here = (UINT64)&map_size;          // Adres zmiennej lokalnej = mniej więcej szczyt stosu
    if (overlaps(stack_here - 0x20000, 0x40000, base, base + bytes)) fail("pod adresem jądra leży stos programu ładującego");
}

static KernelEntry load_kernel(void) {
    UINT64 size = 0;
    UINT8* file = (UINT8*)read_file("kernel.elf", &size);
    if (file == 0) fail("brak pliku \\ae\\kernel.elf");
    ElfHeader* header = (ElfHeader*)file;
    if (size < sizeof(ElfHeader) || header->ident[0] != 0x7F || header->ident[1] != 'E' || header->ident[2] != 'L' ||
        header->ident[3] != 'F' || header->ident[4] != 2 || header->machine != 62 || header->phentsize != sizeof(ElfProgramHeader)) {
        fail("kernel.elf nie jest plikiem ELF64 dla procesora x86-64");
    }

    // Jaki kawałek pamięci FIZYCZNEJ zajmie jądro? Od najniższego do najwyższego adresu segmentów.
    ElfProgramHeader* segments = (ElfProgramHeader*)(file + header->phoff);
    UINT64 lowest = ~0ull, highest = 0;
    for (int i = 0; i < header->phnum; i++) {
        if (segments[i].type != 1 || segments[i].memsz == 0) continue;      // 1 = PT_LOAD
        if (segments[i].offset + segments[i].filesz > size) fail("segment jądra wychodzi poza plik");
        if (segments[i].paddr < lowest) lowest = segments[i].paddr;
        if (segments[i].paddr + segments[i].memsz > highest) highest = segments[i].paddr + segments[i].memsz;
    }
    lowest &= ~0xFFFull;
    UINT64 pages = (highest - lowest + 4095) / 4096;

    // Jądro nie jest przesuwalne: MUSI trafić pod adres, pod który zostało zlinkowane. Prosimy więc
    // o konkretne strony (AllocateAddress). Rodzaj pamięci to "kod programu rozruchowego":
    // nowsze firmware zakazuje wykonywania rozkazów ze stron oznaczonych jako dane.
    if (lowest < KERNEL_AREA_START || lowest + pages * 4096 > KERNEL_AREA_END) fail("jądro nie mieści się w obszarze 1-16 MB");
    UINT64 address = lowest;
    UINT8* build_at = (UINT8*)lowest;               // Gdzie TERAZ składamy obraz jądra
    if (EFI_IS_ERROR(bs->AllocatePages(AllocateAddress, EfiLoaderCode, pages, &address))) {
        // PLAN B (rozdział 12.5). Firmware zajęło już te strony - na prawdziwych komputerach to się zdarza.
        // Jeśli zajęło je na pamięć, która po ExitBootServices i tak będzie wolna, wystarczy poczekać:
        // składamy jądro gdzie indziej, a pod właściwy adres kopiujemy je PO pożegnaniu firmware.
        print("Jądro potrzebuje pamięci fizycznej %p-%p, a firmware już ją zajęło.\n", (void*)lowest, (void*)(lowest + pages * 4096 - 1));
        check_can_move_later(lowest, pages * 4096);
        build_at = (UINT8*)allocate_low(pages * 4096);
        if (build_at == 0) fail("brak pamięci na tymczasową kopię jądra");
        move_from = (UINT64)build_at;
        move_to = lowest;
        move_bytes = pages * 4096;
        print("Plan B: jądro czeka pod adresem %p; przeniosę je po pożegnaniu firmware.\n", (void*)build_at);
    }
    zero_bytes(build_at, pages * 4096);             // Zmienne zerowane (.bss) i tablice stron kodu startowego
    for (int i = 0; i < header->phnum; i++) {
        if (segments[i].type != 1 || segments[i].memsz == 0) continue;
        copy_bytes(build_at + (segments[i].paddr - lowest), file + segments[i].offset, segments[i].filesz);
    }
    print("Jądro: %u KB, miejsce docelowe pod adresem fizycznym %p-%p\n", (UINT32)(size / 1024), (void*)lowest, (void*)(highest - 1));

    // Szukamy naszego nagłówka: napis "AEBOOT64", a za nim adres wejścia dla UEFI.
    // (Adres wejścia z nagłówka ELF prowadzi do bramy 32-bitowej, dla GRUB-a - nie dla nas.)
    const char* text = BOOT_HEADER_TEXT;
    for (UINT64 offset = 0; offset < 8192; offset += 8) {
        const UINT8* p = build_at + offset;
        int match = 1;
        for (int i = 0; i < 8; i++) if (p[i] != (UINT8)text[i]) { match = 0; break; }
        if (match) {
            UINT64 entry = *(const UINT64*)(p + 8);
            bs->FreePages((UINT64)file, (size + 1 + 4095) / 4096);     // Kopia pliku nie jest już potrzebna
            print("Jądro: nagłówek AEBOOT64 znaleziony, wejście 64-bitowe pod adresem %p\n", (void*)entry);
            return (KernelEntry)entry;
        }
    }
    fail("w jądrze nie ma nagłówka AEBOOT64 (to jądro sprzed rozdziału 11.2?)");
    return 0;
}

// ---------------------------------------------------------------------
// PLIK USTAWIEŃ \ae\rozruch.txt - odpowiednik grub.cfg. Linie:
//      tryb 1024x768           żądany tryb graficzny; zamiast rozmiaru może stać słowo:
//                                  firmware    - zostaw tryb, który ustawiło firmware (zwykle własny tryb monitora)
//                                  najwiekszy  - największy, jaki obsługuje nasze jądro
//      czekaj 3                ile sekund menu czeka na klawisz
//      pozycja TYTUŁ = PARAMETRY    pozycja menu: tytuł i parametry startowe jądra (mogą być puste)
//      modul PLIK NAZWA        wczytaj plik \ae\PLIK i podaj go jądru pod nazwą NAZWA
// ---------------------------------------------------------------------
#define MODE_EXACT    0
#define MODE_FIRMWARE 1
#define MODE_LARGEST  2
static int mode_policy = MODE_EXACT;
static unsigned int wanted_width = 1024, wanted_height = 768;
static unsigned int menu_wait_seconds = 3;

#define MENU_MAX 9          // Dziewięć pozycji: tyle, ile cyfr od 1 do 9 (do rozdziału 13.2 było 8)
// (Plik menu dla emulatora ma od rozdziału 13.6 dziesięć linii "pozycja" - dziesiąta się nie mieści i jest
// pomijana; obraz na prawdziwy sprzęt gubi po drodze pozycję "Z dyskiem SATA" i ma ich dokładnie dziewięć.)
static struct { char title[64]; char parameters[64]; } menu[MENU_MAX];
static unsigned int menu_count = 0;
static char* settings_text = 0;         // Cały plik ustawień w pamięci

static int starts_with(const char* line, const char* word, const char** rest) {
    while (*word != 0) { if (*line++ != *word++) return 0; }
    if (*line != ' ' && *line != 0) return 0;
    while (*line == ' ') line++;
    *rest = line;
    return 1;
}

static unsigned int read_number(const char** text) {
    unsigned int value = 0;
    while (**text >= '0' && **text <= '9') value = value * 10 + (unsigned int)(*(*text)++ - '0');
    return value;
}

static void load_module(const char* file_name, const char* name) {
    if (info->module_count >= BOOT_MAX_MODULES) fail("za dużo modułów w pliku rozruch.txt");
    UINT64 size = 0;
    void* data = read_file(file_name, &size);
    if (data == 0) { print("Moduł %s: nie da się wczytać pliku\n", file_name); fail("brak pliku modułu"); }
    BootModule* module = &info->modules[info->module_count++];
    module->start = (UINT64)data;
    module->size = size;
    copy_text(module->name, sizeof(module->name), name);
}

// Plik czytamy dwa razy. Za pierwszym razem (load_modules = 0) tylko ustawienia i pozycje menu -
// szybko, żeby menu pojawiło się od razu. Za drugim (load_modules = 1) wczytujemy moduły.
// Linie tniemy "w miejscu", wpisując zera na ich końcach, ale za każdym razem na świeżej kopii pliku.
static void read_settings(int load_modules) {
    UINT64 size = 0;
    settings_text = (char*)read_file("rozruch.txt", &size);
    if (settings_text == 0) fail("brak pliku \\ae\\rozruch.txt");
    UINT64 total = 0;
    char* line = settings_text;
    while (*line != 0) {
        // Wycinamy jedną linię: koniec to znak nowej linii (z ewentualnym CR przed nim)
        char* end = line;
        while (*end != 0 && *end != '\n') end++;
        char* next = (*end == '\n') ? end + 1 : end;
        while (end > line && (end[-1] == '\r' || end[-1] == ' ')) end--;
        *end = 0;

        const char* rest;
        if (load_modules) {
            if (starts_with(line, "modul", &rest)) {
                char file_name[48];
                unsigned int n = 0;
                while (*rest != 0 && *rest != ' ' && n < sizeof(file_name) - 1) file_name[n++] = *rest++;
                file_name[n] = 0;
                while (*rest == ' ') rest++;
                load_module(file_name, *rest != 0 ? rest : file_name);
                total += info->modules[info->module_count - 1].size;
            }
        } else if (starts_with(line, "tryb", &rest)) {
            const char* word;
            if (starts_with(rest, "firmware", &word)) mode_policy = MODE_FIRMWARE;
            else if (starts_with(rest, "najwiekszy", &word)) mode_policy = MODE_LARGEST;
            else {
                mode_policy = MODE_EXACT;
                wanted_width = read_number(&rest);
                if (*rest == 'x') rest++;
                wanted_height = read_number(&rest);
            }
        } else if (starts_with(line, "czekaj", &rest)) {
            menu_wait_seconds = read_number(&rest);
        } else if (starts_with(line, "zajmij", &rest)) {
            // DO ĆWICZEŃ: udajemy firmware, które zajęło pamięć pod adresem jądra.
            //   zajmij uslugi       - na pamięć usług rozruchowych (po starcie wolna -> zadziała plan B)
            //   zajmij zastrzezona  - na pamięć zastrzeżoną (nie do ruszenia -> program ładujący odmówi)
            const char* word;
            UINT64 address = KERNEL_AREA_START;
            UINT32 type = starts_with(rest, "zastrzezona", &word) ? EfiReservedMemoryType : EfiBootServicesData;
            if (!EFI_IS_ERROR(bs->AllocatePages(AllocateAddress, type, 64, &address)))
                print("Ćwiczenie: zająłem 64 strony pod adresem 1 MB (rodzaj pamięci %u)\n", type);
        } else if (starts_with(line, "pozycja", &rest) && menu_count < MENU_MAX) {
            // Tytuł sięga do znaku '=', za nim (opcjonalnie) parametry
            unsigned int n = 0;
            while (*rest != 0 && *rest != '=' && n < sizeof(menu[0].title) - 1) menu[menu_count].title[n++] = *rest++;
            while (n > 0 && menu[menu_count].title[n - 1] == ' ') n--;
            menu[menu_count].title[n] = 0;
            if (*rest == '=') rest++;
            while (*rest == ' ') rest++;
            copy_text(menu[menu_count].parameters, sizeof(menu[0].parameters), rest);
            menu_count++;
        }
        line = next;
    }
    if (load_modules) print("Moduły: %u plików, razem %u KB\n", info->module_count, (UINT32)(total / 1024));
    bs->FreePages((UINT64)settings_text, (size + 1 + 4095) / 4096);
}

// ---------------------------------------------------------------------
// GRAFIKA
// ---------------------------------------------------------------------
// Granice, w których mieści się nasze jądro (te same liczby sprawdza screen_init w jądrze)
#define MIN_WIDTH 800
#define MIN_HEIGHT 600
#define MAX_WIDTH 1920
#define MAX_HEIGHT 1200

static EFI_GRAPHICS_OUTPUT_PROTOCOL* gop = 0;

static int mode_usable(const EFI_GRAPHICS_OUTPUT_MODE_INFORMATION* m) {
    if (m->PixelFormat != PixelBlueGreenRedReserved8BitPerColor && m->PixelFormat != PixelRedGreenBlueReserved8BitPerColor) return 0;
    return m->HorizontalResolution >= MIN_WIDTH && m->VerticalResolution >= MIN_HEIGHT &&
           m->HorizontalResolution <= MAX_WIDTH && m->VerticalResolution <= MAX_HEIGHT;
}

static void find_graphics(void) {
    EFI_GUID gop_guid = EFI_GRAPHICS_OUTPUT_PROTOCOL_GUID;
    if (EFI_IS_ERROR(bs->LocateProtocol(&gop_guid, 0, (void**)&gop)) || gop == 0) fail("firmware nie ma grafiki (protokołu GOP)");
    // Słowa "firmware" i "najwiekszy" zamieniamy na konkretny rozmiar - menu będzie mogło go pokazać
    if (mode_policy == MODE_FIRMWARE) {
        wanted_width = gop->Mode->Info->HorizontalResolution;
        wanted_height = gop->Mode->Info->VerticalResolution;
    } else if (mode_policy == MODE_LARGEST) {
        UINT64 best = 0;
        for (UINT32 mode = 0; mode < gop->Mode->MaxMode; mode++) {
            UINTN info_size = 0;
            EFI_GRAPHICS_OUTPUT_MODE_INFORMATION* m = 0;
            if (EFI_IS_ERROR(gop->QueryMode(gop, mode, &info_size, &m)) || !mode_usable(m)) continue;
            UINT64 area = (UINT64)m->HorizontalResolution * m->VerticalResolution;
            if (area > best) { best = area; wanted_width = m->HorizontalResolution; wanted_height = m->VerticalResolution; }
        }
    }
}

// Klawisz G w menu: następny (większy) tryb z listy firmware; po największym wracamy do najmniejszego
static void next_graphics_mode(void) {
    UINT64 now = (UINT64)wanted_width * wanted_height, next = ~0ull, smallest = ~0ull;
    unsigned int next_w = 0, next_h = 0, small_w = 0, small_h = 0;
    for (UINT32 mode = 0; mode < gop->Mode->MaxMode; mode++) {
        UINTN info_size = 0;
        EFI_GRAPHICS_OUTPUT_MODE_INFORMATION* m = 0;
        if (EFI_IS_ERROR(gop->QueryMode(gop, mode, &info_size, &m)) || !mode_usable(m)) continue;
        UINT64 area = (UINT64)m->HorizontalResolution * m->VerticalResolution;
        if (area > now && area < next) { next = area; next_w = m->HorizontalResolution; next_h = m->VerticalResolution; }
        if (area < smallest) { smallest = area; small_w = m->HorizontalResolution; small_h = m->VerticalResolution; }
    }
    if (next_w != 0) { wanted_width = next_w; wanted_height = next_h; }
    else if (small_w != 0) { wanted_width = small_w; wanted_height = small_h; }
}

static void set_graphics(void) {
    // Szukamy trybu o żądanym rozmiarze i ze zwykłym, 32-bitowym pikselem
    int found = 0;
    for (UINT32 mode = 0; mode < gop->Mode->MaxMode; mode++) {
        UINTN info_size = 0;
        EFI_GRAPHICS_OUTPUT_MODE_INFORMATION* mode_info = 0;
        if (EFI_IS_ERROR(gop->QueryMode(gop, mode, &info_size, &mode_info))) continue;
        if (mode_info->HorizontalResolution != wanted_width || mode_info->VerticalResolution != wanted_height) continue;
        if (mode_info->PixelFormat != PixelBlueGreenRedReserved8BitPerColor && mode_info->PixelFormat != PixelRedGreenBlueReserved8BitPerColor) continue;
        if (mode != gop->Mode->Mode) gop->SetMode(gop, mode);
        found = 1;
        break;
    }
    // Żądanego trybu nie ma (na prawdziwych komputerach lista bywa krótka: tryb własny monitora
    // i dwa-trzy inne). Bierzemy największy z tych, które jądro obsługuje w całości. Jeśli i takiego
    // nie ma, zostaje tryb firmware - jądro pokaże wtedy grę w środkowym prostokącie ekranu.
    if (!found) {
        UINT64 best = 0;
        UINT32 best_mode = 0;
        for (UINT32 mode = 0; mode < gop->Mode->MaxMode; mode++) {
            UINTN info_size = 0;
            EFI_GRAPHICS_OUTPUT_MODE_INFORMATION* m = 0;
            if (EFI_IS_ERROR(gop->QueryMode(gop, mode, &info_size, &m)) || !mode_usable(m)) continue;
            UINT64 area = (UINT64)m->HorizontalResolution * m->VerticalResolution;
            if (area > best) { best = area; best_mode = mode; }
        }
        if (best != 0 && best_mode != gop->Mode->Mode) gop->SetMode(gop, best_mode);
    }
    // Znaleziony czy nie - opisujemy tryb, który NAPRAWDĘ jest ustawiony
    EFI_GRAPHICS_OUTPUT_MODE_INFORMATION* now = gop->Mode->Info;
    if (now->PixelFormat != PixelBlueGreenRedReserved8BitPerColor && now->PixelFormat != PixelRedGreenBlueReserved8BitPerColor) {
        fail("tryb graficzny ma układ piksela, którego nie obsługujemy");
    }
    int blue_first = now->PixelFormat == PixelBlueGreenRedReserved8BitPerColor;
    info->framebuffer = gop->Mode->FrameBufferBase;
    info->width = now->HorizontalResolution;
    info->height = now->VerticalResolution;
    info->pitch = now->PixelsPerScanLine * 4;       // Linia w pamięci bywa dłuższa niż na ekranie
    info->bits_per_pixel = 32;
    // "Niebieski pierwszy" to bajty B, G, R w pamięci, czyli liczba 0x00RRGGBB - kolejność bajtów znana od tomu 1, zapis 32-bitowy od rozdziału 4.1
    info->red_position = blue_first ? 16 : 0;   info->red_size = 8;
    info->green_position = 8;                   info->green_size = 8;
    info->blue_position = blue_first ? 0 : 16;  info->blue_size = 8;
    print("Grafika: tryb %ux%u (żądany %ux%u), bufor ramki pod adresem %p, %u bajtów na linię\n",
          info->width, info->height, wanted_width, wanted_height, (void*)info->framebuffer, info->pitch);
}

// ---------------------------------------------------------------------
// MENU STARTOWE
// Klawiatura firmware nie ma przerwań, które moglibyśmy przejąć: pytamy "czy coś naciśnięto?"
// (ReadKeyStroke) i w razie odmowy odczekujemy chwilę usługą Stall. Dziesięć pytań na sekundę.
// ---------------------------------------------------------------------
static void show_menu(unsigned int selected) {
    print("\n");
    for (unsigned int i = 0; i < menu_count; i++) {
        print("  %c %u. %s\n", i == selected ? '>' : ' ', i + 1, menu[i].title);
    }
    print("  Tryb graficzny: %ux%u\n", wanted_width, wanted_height);
    print("Klawisze: cyfra = wybór pozycji, G = następny tryb graficzny, Enter = start\n");
}

static void run_menu(void) {
    if (menu_count == 0) return;
    unsigned int selected = 0;
    unsigned int tenths_left = menu_wait_seconds * 10;
    int counting = 1;                       // Odliczanie trwa, dopóki nikt nie dotknie klawiatury
    st->ConIn->Reset(st->ConIn, 0);
    show_menu(selected);
    while (1) {
        EFI_INPUT_KEY key;
        if (!EFI_IS_ERROR(st->ConIn->ReadKeyStroke(st->ConIn, &key))) {
            counting = 0;
            if (key.UnicodeChar == 13) break;                                       // Enter
            if (key.UnicodeChar >= '1' && key.UnicodeChar < '1' + menu_count) { selected = key.UnicodeChar - '1'; show_menu(selected); }
            if (key.UnicodeChar == 'g' || key.UnicodeChar == 'G') { next_graphics_mode(); show_menu(selected); }
            continue;
        }
        if (counting) {
            if (tenths_left == 0) break;
            if (tenths_left % 10 == 0) print("Start za %u s...\n", tenths_left / 10);
            tenths_left--;
        }
        bs->Stall(100000);                  // 100 000 mikrosekund = jedna dziesiąta sekundy
    }
    copy_text(info->cmdline, sizeof(info->cmdline), menu[selected].parameters);
    print("Wybrano: %s (parametry jądra: \"%s\"), tryb %ux%u\n", menu[selected].title, menu[selected].parameters, wanted_width, wanted_height);
}

// ---------------------------------------------------------------------
// ACPI
// ---------------------------------------------------------------------
static int same_guid(const EFI_GUID* a, const EFI_GUID* b) {
    const UINT8* x = (const UINT8*)a;
    const UINT8* y = (const UINT8*)b;
    for (int i = 0; i < 16; i++) if (x[i] != y[i]) return 0;
    return 1;
}

static void find_acpi(void) {
    EFI_GUID acpi20 = EFI_ACPI_20_TABLE_GUID, acpi10 = EFI_ACPI_10_TABLE_GUID;
    for (UINTN i = 0; i < st->NumberOfTableEntries; i++) {
        EFI_CONFIGURATION_TABLE* table = &st->ConfigurationTable[i];
        // Wolimy wersję 2.0 (zna 64-bitowy spis tablic); 1.0 bierzemy, gdy nie ma nic lepszego
        if (same_guid(&table->VendorGuid, &acpi20)) info->acpi_rsdp = (UINT64)table->VendorTable;
        else if (same_guid(&table->VendorGuid, &acpi10) && info->acpi_rsdp == 0) info->acpi_rsdp = (UINT64)table->VendorTable;
    }
    print("ACPI: wskaźnik główny (RSDP) pod adresem %p\n", (void*)info->acpi_rsdp);
}

// ---------------------------------------------------------------------
// MAPA PAMIĘCI I POŻEGNANIE Z FIRMWARE
// ---------------------------------------------------------------------
// Rodzaje pamięci UEFI tłumaczymy na sześć naszych. Najważniejsza decyzja: pamięć usług ROZRUCHOWYCH
// (kod i dane firmware potrzebne tylko do startu) jest po ExitBootServices wolna - bierzemy ją.
// Pamięci usług STAŁYCH (runtime) nie wolno ruszać nigdy.
static unsigned int translate_type(UINT32 type) {
    switch (type) {
        case EfiConventionalMemory:
        case EfiBootServicesCode:
        case EfiBootServicesData:       return BOOT_MEMORY_FREE;
        case EfiLoaderCode:
        case EfiLoaderData:             return BOOT_MEMORY_LOADER;
        case EfiACPIReclaimMemory:      return BOOT_MEMORY_ACPI;
        case EfiRuntimeServicesCode:
        case EfiRuntimeServicesData:    return BOOT_MEMORY_FIRMWARE;
        case EfiMemoryMappedIO:
        case EfiMemoryMappedIOPortSpace: return BOOT_MEMORY_DEVICE;
        default:                        return BOOT_MEMORY_RESERVED;
    }
}

// Przepisuje mapę UEFI do Listu Polecającego. Sąsiednie obszary tego samego rodzaju skleja w jeden:
// firmware potrafi podać ich setki, a nam wystarcza obraz z lotu ptaka.
// Woła się to PO pożegnaniu firmware, kiedy nie ma już jak zgłosić błędu na ekranie - dlatego ta
// funkcja nie ma prawa zawieść. Jeśli obszarów jest za dużo, nadmiarowe pomijamy (jądro uzna tę
// pamięć za nieistniejącą: stracimy trochę RAM-u, ale wystartujemy) i zostawiamy o tym znak w liście.
static void convert_memory_map(const UINT8* map, UINTN map_size, UINTN descriptor_size) {
    info->region_count = 0;
    info->regions_dropped = 0;
    for (UINTN offset = 0; offset + descriptor_size <= map_size; offset += descriptor_size) {
        const EFI_MEMORY_DESCRIPTOR* d = (const EFI_MEMORY_DESCRIPTOR*)(map + offset);
        unsigned int type = translate_type(d->Type);
        UINT64 length = d->NumberOfPages * 4096;
        if (info->region_count > 0) {
            BootMemoryRegion* last = &info->regions[info->region_count - 1];
            if (last->type == type && last->base + last->length == d->PhysicalStart) { last->length += length; continue; }
        }
        if (info->region_count >= BOOT_MAX_REGIONS) { info->regions_dropped++; continue; }
        BootMemoryRegion* region = &info->regions[info->region_count++];
        region->base = d->PhysicalStart;
        region->length = length;
        region->type = type;
    }
}

static void exit_boot_services(EFI_HANDLE image) {
    // Bufor na mapę przydzielamy Z ZAPASEM i ZAWCZASU: każdy przydział pamięci zmienia mapę,
    // a między pobraniem mapy i pożegnaniem nie wolno nam zmienić już niczego.
    UINTN map_size = 0, key = 0, descriptor_size = 0;
    UINT32 version = 0;
    bs->GetMemoryMap(&map_size, 0, &key, &descriptor_size, &version);
    UINTN buffer_size = map_size + 32 * descriptor_size;
    UINT8* map = (UINT8*)allocate_low(buffer_size);
    if (map == 0) fail("brak pamięci na mapę pamięci");

    print("Żegnam firmware (ExitBootServices) i skaczę do jądra.\n");
    // ExitBootServices przyjmuje "klucz" mapy pamięci: dowód, że znamy jej AKTUALNY stan.
    // Jeśli mapa zmieniła się po jej pobraniu (firmware samo coś przydzieliło, np. obsługując
    // zegar), klucz jest nieważny i trzeba spróbować jeszcze raz - już bez żadnych innych wywołań.
    for (int attempt = 0; attempt < 4; attempt++) {
        map_size = buffer_size;
        if (EFI_IS_ERROR(bs->GetMemoryMap(&map_size, (EFI_MEMORY_DESCRIPTOR*)map, &key, &descriptor_size, &version))) continue;
        if (!EFI_IS_ERROR(bs->ExitBootServices(image, key))) {
            // OD TEJ LINII NIE MA FIRMWARE. Żadnego print na ekran, żadnych plików, żadnej pamięci na żądanie.
            efilib_console_off();
            // PLAN B: plac budowy jest już wolny - przenosimy jądro pod jego adres.
            // W mapie pamięci to miejsce zostanie opisane jako "wolne" (tak widziało je firmware), a miejsce
            // po tymczasowej kopii - jako zajęte przez program ładujący. Pierwsze nie szkodzi: jądro zna
            // własne granice od linkera i swoich ramek nikomu nie odda. Drugie kosztuje nas megabajt.
            if (move_bytes != 0) copy_bytes((void*)move_to, (const void*)move_from, move_bytes);
            convert_memory_map(map, map_size, descriptor_size);
            return;
        }
    }
    fail("firmware cztery razy odrzuciło ExitBootServices");
}

EFI_STATUS EFIAPI efi_main(EFI_HANDLE image, EFI_SYSTEM_TABLE* system_table) {
    st = system_table;
    bs = st->BootServices;
    efilib_init(st);
    print("=== ASCII Empire: program ładujący UEFI ===\n");
    bs->SetWatchdogTimer(0, 0, 0, 0);

    info = (BootInfo*)allocate_low(sizeof(BootInfo));
    if (info == 0) fail("brak pamięci poniżej 1 GB na List Polecający");
    zero_bytes(info, sizeof(BootInfo));
    info->magic = BOOT_INFO_MAGIC;
    copy_text(info->loader_name, sizeof(info->loader_name), "ASCII Empire UEFI");
    // Wizytówka firmware: nazwa producenta (napis 16-bitowy - bierzemy z niego zwykłe litery) i numery wersji.
    // Trafi do dziennika jądra; przy zgłaszaniu kłopotów z konkretnym komputerem to pierwsza potrzebna informacja.
    unsigned int n = 0;
    for (const CHAR16* v = st->FirmwareVendor; v != 0 && *v != 0 && n < sizeof(info->firmware_vendor) - 1; v++)
        info->firmware_vendor[n++] = (*v >= 32 && *v < 127) ? (char)*v : '?';
    info->firmware_vendor[n] = 0;
    info->firmware_revision = st->FirmwareRevision;
    info->uefi_revision = st->Hdr.Revision;

    own_image = image;
    open_boot_volume(image);
    read_settings(0);               // Ustawienia i pozycje menu
    find_graphics();
    run_menu();                     // Gracz wybiera pozycję i tryb graficzny
    KernelEntry kernel = load_kernel();
    read_settings(1);               // Moduły
    find_acpi();
    set_graphics();
    exit_boot_services(image);

    kernel(info);                   // Stąd już nie wracamy
    while (1) __asm__ volatile("hlt");
    return EFI_SUCCESS;
}

// KOTWICA RELOKACJI (rozdział 12.6)
// Nasz kod sięga po dane adresami liczonymi od bieżącego rozkazu, więc nie zawiera ani jednego
// adresu "na sztywno" - i konsolidator nie ma czego wpisać do tablicy relokacji (sekcja .reloc).
// Program przenośny bez tej tablicy jest poprawny i wzorcowe firmware (EDK II) go przyjmuje.
// Mimo to biblioteka gnu-efi od lat dokleja programom UEFI sztuczną tablicę "na wszelki wypadek".
// Robimy to samo, tylko uczciwiej: ta zmienna trzyma jeden prawdziwy adres bezwzględny, więc
// tablica relokacji istnieje i ma jeden wpis. Koszt: 12 bajtów.
void* volatile relocation_anchor = (void*)efi_main;
