// --- PLIK: src/pmm.c ---
// Księgi Katastralne: zarządca fizycznych ramek pamięci.
// Cała pamięć RAM jest podzielona na ramki po 4 KB. O każdej ramce pamiętamy
// dokładnie jedną rzecz - czy jest zajęta - więc wystarczy nam JEDEN BIT na ramkę.

#include "io.h"
#include "kprintf.h"
#include "panic.h"
#include "timer.h"
#include "sync.h"
#include "pmm.h"
#include "vmm.h"
#include "bootinfo.h"

// OD ROZDZIAŁU 10.4 zarządca nie ma już granicy 4 GB.
//   - Bitmapa nie jest stałą tablicą w jądrze: jej rozmiar wynika z mapy pamięci, a miejsce na nią
//     wybieramy sami, w pierwszym wolnym kawałku RAM-u za jądrem i modułami.
//   - Pamięć dzielimy na dwie STREFY. Część urządzeń (nasze sterowniki AHCI, e1000, AC'97 i xHCI)
//     przyjmuje adresy buforów jako liczby 32-bitowe - ramka spod adresu powyżej 4 GB jest dla nich
//     nieosiągalna. Dlatego zwykłe przydziały bierzemy OD GÓRY pamięci, a ramki dla urządzeń
//     (pmm_alloc_frame_low) od dołu. Strefa niska zostaje dla tych, którzy nie mają wyboru.
#define MAX_PHYSICAL   (64ull * 1024 * 1024 * 1024)     // Tyle pamięci obsługujemy: 64 GB (bitmapa: 2 MB)
#define LOW_ZONE_END   0x100000000ull                   // Granica stref: 4 GB
#define BOOT_LIMIT     0x40000000ull                    // Tablice z kernel_entry.asm pokazują tylko pierwszy gigabajt
#define BITS_PER_WORD  32

// Bit = 1: ramka zajęta (albo nie istnieje). Bit = 0: ramka wolna.
static unsigned int* frame_bitmap = 0;
static unsigned int max_frames = 0;      // Ile ramek opisuje bitmapa
static unsigned int bitmap_words = 0;

static Spinlock pmm_lock = SPINLOCK_INIT;      // Pilnuje bitmapy i liczników
static unsigned int total_frames = 0;    // Ramki, które w ogóle są RAM-em
static unsigned int free_frames = 0;     // Ramki wolne w tej chwili
static unsigned int high_total = 0;      // Ile ramek RAM-u leży powyżej 4 GB
static unsigned int highest_frame = 0;   // Numer ostatniej ramki RAM-u
static unsigned int low_hint = 0;        // Strefa niska: od którego słowa bitmapy szukać w górę
static unsigned int top_hint = 0;        // Zwykłe przydziały: od którego słowa szukać w dół
// Dopóki działają tablice stron z kernel_entry.asm, jądro widzi tylko pierwszy gigabajt pamięci.
// Ramka spoza niego byłaby bezużyteczna - nie dałoby się jej nawet wyzerować.
static unsigned int general_limit = 0;   // Zwykłe przydziały biorą ramki o numerach poniżej tej liczby

// Granice jądra ze skryptu Linkera: początek jako adres fizyczny, koniec jako wirtualny
extern char _kernel_physical_start[], _kernel_end[];

// --- Trzy podstawowe operacje na bitach ---
static void bit_set(unsigned int frame)   { frame_bitmap[frame / BITS_PER_WORD] |=  (1u << (frame % BITS_PER_WORD)); }
static void bit_clear(unsigned int frame) { frame_bitmap[frame / BITS_PER_WORD] &= ~(1u << (frame % BITS_PER_WORD)); }
static int  bit_test(unsigned int frame)  { return (frame_bitmap[frame / BITS_PER_WORD] >> (frame % BITS_PER_WORD)) & 1; }

// Oznacza jako wolne wszystkie ramki, które W CAŁOŚCI mieszczą się w obszarze [start, end)
static void release_region(u64 start, u64 end) {
    u64 first = (start + PAGE_SIZE - 1) / PAGE_SIZE;   // Zaokrąglenie w górę
    u64 last  = end / PAGE_SIZE;                       // Zaokrąglenie w dół
    for (u64 frame = first; frame < last && frame < max_frames; frame++) {
        if (bit_test((unsigned int)frame)) {
            bit_clear((unsigned int)frame);
            total_frames++;
            free_frames++;
            if (frame >= LOW_ZONE_END / PAGE_SIZE) high_total++;
            if ((unsigned int)frame > highest_frame) highest_frame = (unsigned int)frame;
        }
    }
}

// Oznacza jako zajęte wszystkie ramki, których obszar [start, end) choćby dotyka
static void reserve_region(uptr start, uptr end) {
    uptr first = start / PAGE_SIZE;                           // Zaokrąglenie w dół
    uptr last  = (end + PAGE_SIZE - 1) / PAGE_SIZE;           // Zaokrąglenie w górę
    for (uptr frame = first; frame < last && frame < max_frames; frame++) {
        if (!bit_test((unsigned int)frame)) {
            bit_set((unsigned int)frame);
            free_frames--;
        }
    }
}

// Czy obszar [from, from + size) nachodzi na jądro albo na któryś moduł? Jeśli tak - zwraca adres,
// pod którym przeszkoda się kończy; jeśli nie - zero. GRUB kładzie moduły w pamięci, którą mapa
// opisuje jako WOLNĄ, więc sama mapa nie wystarczy, żeby bezpiecznie wybrać miejsce na bitmapę.
static u64 bitmap_collision(u64 from, u64 size) {
    u64 kernel_start = (uptr)_kernel_physical_start, kernel_end = V2P(_kernel_end);
    if (from < kernel_end && from + size > kernel_start) return kernel_end;
    for (unsigned int i = 0; i < boot_info.module_count; i++) {
        u64 start = boot_info.modules[i].start, end = start + boot_info.modules[i].size;
        if (from < end && from + size > start) return end;
    }
    return 0;
}

void pmm_init() {
    // 1. Ile pamięci w ogóle jest? Szukamy końca najwyżej położonego kawałka wolnego RAM-u.
    u64 ram_end = 0;
    for (unsigned int i = 0; i < boot_info.region_count; i++) {
        const BootMemoryRegion* region = &boot_info.regions[i];
        if (region->type == BOOT_MEMORY_FREE && region->base + region->length > ram_end) ram_end = region->base + region->length;
    }
    if (ram_end > MAX_PHYSICAL) ram_end = MAX_PHYSICAL;
    max_frames = (unsigned int)(ram_end / PAGE_SIZE);
    bitmap_words = (max_frames + BITS_PER_WORD - 1) / BITS_PER_WORD;
    uptr bitmap_bytes = (uptr)bitmap_words * sizeof(unsigned int);

    // 2. Miejsce na bitmapę: pierwszy kawałek wolnego RAM-u odpowiedniej wielkości, który leży
    //    powyżej pierwszego megabajta, PRZED końcem pierwszego gigabajta (dalej jeszcze nie widzimy)
    //    i nie nachodzi ani na jądro, ani na żaden moduł (patrz bitmap_collision wyżej).
    uptr bitmap_physical = 0;
    for (unsigned int i = 0; i < boot_info.region_count && bitmap_physical == 0; i++) {
        const BootMemoryRegion* region = &boot_info.regions[i];
        if (region->type != BOOT_MEMORY_FREE) continue;
        u64 from = region->base > 0x100000 ? region->base : 0x100000;
        u64 to = region->base + region->length < BOOT_LIMIT ? region->base + region->length : BOOT_LIMIT;
        while (1) {
            from = (from + PAGE_SIZE - 1) & ~(u64)(PAGE_SIZE - 1);
            if (from >= to || to - from < bitmap_bytes) break;
            u64 obstacle_end = bitmap_collision(from, bitmap_bytes);
            if (obstacle_end == 0) { bitmap_physical = (uptr)from; break; }
            from = obstacle_end;                    // Próbujemy tuż za przeszkodą
        }
    }
    if (bitmap_physical == 0) panic("Za mało pamięci RAM na bitmapę ramek");
    frame_bitmap = (unsigned int*)P2V(bitmap_physical);

    // 3. Na początek uznajemy, że WSZYSTKO jest zajęte. Bezpieczniej omyłkowo
    //    nie użyć wolnej ramki, niż omyłkowo rozdać cudzą.
    for (unsigned int i = 0; i < bitmap_words; i++) frame_bitmap[i] = 0xFFFFFFFF;

    // 4. Zwalniamy to, co mapa pamięci opisuje jako wolny RAM.
    for (unsigned int i = 0; i < boot_info.region_count; i++) {
        const BootMemoryRegion* region = &boot_info.regions[i];
        if (region->type == BOOT_MEMORY_FREE) release_region(region->base, region->base + region->length);
    }

    // 5. Z powrotem zajmujemy to, czego ruszać nie wolno (wszędzie adresy FIZYCZNE):
    //    a) pierwszy megabajt (zmienne BIOS-u, pamięć karty graficznej, drobiazgi programu rozruchowego)
    reserve_region(0, 0x100000);
    //    b) samo jądro: kod, dane i zmienne
    reserve_region((uptr)_kernel_physical_start, V2P(_kernel_end));
    //    c) moduły: pliki, które program rozruchowy położył w pamięci
    for (unsigned int i = 0; i < boot_info.module_count; i++) {
        reserve_region(boot_info.modules[i].start, boot_info.modules[i].start + boot_info.modules[i].size);
    }
    //    d) samą bitmapę - opisuje także ramki, w których leży
    reserve_region(bitmap_physical, bitmap_physical + bitmap_bytes);
    //    Struktur GRUB-a pilnować już nie trzeba: wszystko, co ważne, przepisaliśmy do boot_info.

    general_limit = max_frames < BOOT_LIMIT / PAGE_SIZE ? max_frames : (unsigned int)(BOOT_LIMIT / PAGE_SIZE);
    top_hint = (general_limit - 1) / BITS_PER_WORD;

    kprintf("Ramki: %u wszystkich (%u MB), %u wolnych (%u MB), jądro zajmuje %u KB\n",
            total_frames, total_frames / 256, free_frames, free_frames / 256,
            (unsigned int)((V2P(_kernel_end) - (uptr)_kernel_physical_start) / 1024));
    kprintf("  bitmapa ramek: %lu KB pod adresem fizycznym %p, opisuje pamięć do %p\n",
            bitmap_bytes / 1024, (void*)bitmap_physical, (void*)((uptr)max_frames * PAGE_SIZE - 1));
    kprintf("  strefy: poniżej 4 GB %u ramek (%u MB), powyżej 4 GB %u ramek (%u MB)\n",
            total_frames - high_total, (total_frames - high_total) / 256, high_total, high_total / 256);
}

// Woła ją vmm_init() po przełączeniu na docelowe tablice stron: od tej chwili jądro widzi całą pamięć
void pmm_all_memory_visible() {
    spin_lock(&pmm_lock);
    general_limit = max_frames;
    top_hint = (max_frames - 1) / BITS_PER_WORD;
    spin_unlock(&pmm_lock);
}

// Zajmuje wolną ramkę w słowie 'w' bitmapy (o numerze poniżej 'limit'); 0 = w tym słowie nic nie ma.
// Przy szukaniu od góry bierzemy najwyższy wolny bit, przy szukaniu od dołu - najniższy.
static uptr take_from_word(unsigned int w, unsigned int limit, int from_top) {
    if (frame_bitmap[w] == 0xFFFFFFFF) return 0;         // 32 zajęte ramki naraz - pomijamy
    for (unsigned int n = 0; n < BITS_PER_WORD; n++) {
        unsigned int bit = from_top ? BITS_PER_WORD - 1 - n : n;
        unsigned int frame = w * BITS_PER_WORD + bit;
        if (frame >= limit || (frame_bitmap[w] & (1u << bit))) continue;
        bit_set(frame);
        free_frames--;
        return (uptr)frame * PAGE_SIZE;                  // Mnożenie 64-bitowe: numer ramki powyżej 4 GB razy 4096
    }
    return 0;
}

// Zwykły przydział: szukamy OD GÓRY pamięci w dół (bez zabezpieczeń - patrz pmm_alloc_frame niżej)
static uptr take_one_frame() {
    if (free_frames == 0 || general_limit == 0) return 0;
    unsigned int w = top_hint;
    while (1) {
        uptr address = take_from_word(w, general_limit, 1);
        if (address != 0) { top_hint = w; return address; }
        if (w == 0) return 0;
        w--;
    }
}

// Przydział dla urządzeń: szukamy OD DOŁU i tylko poniżej 4 GB
static uptr take_one_low_frame() {
    unsigned int limit = max_frames < LOW_ZONE_END / PAGE_SIZE ? max_frames : (unsigned int)(LOW_ZONE_END / PAGE_SIZE);
    unsigned int words = (limit + BITS_PER_WORD - 1) / BITS_PER_WORD;
    for (unsigned int w = low_hint; w < words; w++) {
        uptr address = take_from_word(w, limit, 0);
        if (address != 0) { low_hint = w; return address; }
    }
    return 0;
}

// Szukanie ciągu wolnych ramek - zawsze w strefie niskiej, bo proszą o nie sterowniki
static uptr take_frame_run(unsigned int count) {
    if (count == 0 || count > free_frames) return 0;
    unsigned int limit = max_frames < LOW_ZONE_END / PAGE_SIZE ? max_frames : (unsigned int)(LOW_ZONE_END / PAGE_SIZE);

    // Szukamy 'count' wolnych ramek pod rząd. 'run' liczy, ile już mamy w bieżącym ciągu.
    unsigned int run = 0;
    for (unsigned int frame = 0; frame < limit; frame++) {
        if (bit_test(frame)) {
            run = 0;                                      // Ciąg przerwany - liczymy od nowa
            continue;
        }
        run++;
        if (run == count) {
            unsigned int first = frame - count + 1;
            for (unsigned int f = first; f <= frame; f++) bit_set(f);
            free_frames -= count;
            return (uptr)first * PAGE_SIZE;
        }
    }
    return 0;
}

// ZARZĄDCA DLA WIELU WĄTKÓW
// Bitmapa i licznik wolnych ramek są wspólne. Przydział to "znajdź zero, wpisz jedynkę" -
// gdyby dwa wątki zrobiły to naraz, mogłyby dostać TĘ SAMĄ ramkę. Stąd blokada.
uptr pmm_alloc_frame() {
    spin_lock(&pmm_lock);
    uptr frame = take_one_frame();
    spin_unlock(&pmm_lock);
    return frame;
}

uptr pmm_alloc_frame_low() {
    spin_lock(&pmm_lock);
    uptr frame = take_one_low_frame();
    spin_unlock(&pmm_lock);
    return frame;
}

uptr pmm_alloc_frames(unsigned int count) {
    spin_lock(&pmm_lock);
    uptr first = take_frame_run(count);
    spin_unlock(&pmm_lock);
    return first;
}

void pmm_free_frame(uptr address) {
    spin_lock(&pmm_lock);
    uptr number = address / PAGE_SIZE;

    // Trzy błędy, których nie wolno puścić płazem
    if ((address % PAGE_SIZE) != 0) panic("pmm_free_frame: adres nie jest początkiem ramki");
    if (number >= max_frames)       panic("pmm_free_frame: adres spoza pamięci RAM");
    unsigned int frame = (unsigned int)number;
    if (!bit_test(frame))           panic("pmm_free_frame: ta ramka już jest wolna (podwójne zwolnienie)");

    bit_clear(frame);
    free_frames++;
    // Zwolniona ramka może leżeć poza miejscem, od którego zaczynamy szukanie - poprawiamy wskazówki
    if (frame / BITS_PER_WORD < low_hint) low_hint = frame / BITS_PER_WORD;
    if (frame / BITS_PER_WORD > top_hint && frame < general_limit) top_hint = frame / BITS_PER_WORD;
    spin_unlock(&pmm_lock);
}

void pmm_free_frames(uptr address, unsigned int count) {
    for (unsigned int i = 0; i < count; i++) {
        pmm_free_frame(address + (uptr)i * PAGE_SIZE);
    }
}

unsigned int pmm_free_count()  { return free_frames; }
unsigned int pmm_total_count() { return total_frames; }
unsigned int pmm_high_count()  { return high_total; }

uptr pmm_highest_address() {
    return ((uptr)highest_frame + 1) * PAGE_SIZE;
}

// TEST ZARZĄDCY
// Przydzielamy tysiące ramek. Żeby nie potrzebować osobnej tablicy na ich adresy,
// na początku KAŻDEJ ramki zapisujemy adres poprzednio przydzielonej - powstaje łańcuch.
// Obok zapisujemy podpis (adres własny ramki), po którym poznamy, czy nikt jej nie nadpisał.
void pmm_self_test() {
    unsigned int free_before = free_frames;
    unsigned long long start_cycles = read_cycle_counter();
    unsigned int wanted = free_frames < 8192 ? free_frames : 8192;
    unsigned int errors = 0;

    kprintf("[%u] Test ramek: przydzielam %u ramek (%u MB)...\n", global_ticks, wanted, wanted / 256);

    uptr chain = 0;                         // Adres ostatnio przydzielonej ramki
    uptr lowest = ~(uptr)0, highest = 0;
    for (unsigned int i = 0; i < wanted; i++) {
        uptr frame = pmm_alloc_frame();
        if (frame == 0) { errors++; break; }
        uptr* words = (uptr*)P2V(frame);    // Ramka to adres fizyczny!
        words[0] = chain;                   // Wskaźnik na poprzednią ramkę
        words[1] = frame ^ 0xCAFEBABE;      // Podpis
        chain = frame;
        if (frame < lowest) lowest = frame;
        if (frame > highest) highest = frame;
    }
    kprintf("      przydzielone: od %p do %p, wolnych zostało %u\n", (void*)lowest, (void*)highest, free_frames);

    // Idziemy po łańcuchu od końca: sprawdzamy podpis i oddajemy ramkę
    unsigned int released = 0;
    while (chain != 0) {
        uptr* words = (uptr*)P2V(chain);
        uptr previous = words[0];
        if (words[1] != (chain ^ 0xCAFEBABE)) errors++;   // Ktoś pisał po naszej ramce?!
        pmm_free_frame(chain);
        released++;
        chain = previous;
    }

    if (released != wanted || free_frames != free_before) errors++;
    unsigned int cycles_per_frame = (unsigned int)((read_cycle_counter() - start_cycles) / (wanted + 1));
    kprintf("      zwolnione: %u, wolnych ramek przed testem %u, po teście %u\n", released, free_before, free_frames);
    kprintf("      koszt: średnio %u cykli procesora na przydzielenie i zwolnienie jednej ramki\n", cycles_per_frame);
    kprintf("[%u] Test ramek: %s\n", global_ticks, errors == 0 ? "ZALICZONY" : "BŁĄD!");
}
