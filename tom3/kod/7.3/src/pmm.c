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

// Procesor 32-bitowy adresuje 4 GB, czyli 1 048 576 ramek po 4 KB.
// Bitmapa na wszystkie zajmuje 1 048 576 bitów = 131 072 bajty = 128 KB.
#define MAX_FRAMES   (1024 * 1024)
#define BITS_PER_WORD 32

// Bit = 1: ramka zajęta (albo nie istnieje). Bit = 0: ramka wolna.
static unsigned int frame_bitmap[MAX_FRAMES / BITS_PER_WORD];

static Spinlock pmm_lock = SPINLOCK_INIT;      // Pilnuje bitmapy i liczników
static unsigned int total_frames = 0;    // Ramki, które w ogóle są RAM-em
static unsigned int free_frames = 0;     // Ramki wolne w tej chwili
static unsigned int search_hint = 0;     // Od którego słowa bitmapy zacząć szukanie
static unsigned int highest_frame = 0;   // Numer ostatniej ramki RAM-u

// Granice jądra ze skryptu Linkera: początek jako adres fizyczny, koniec jako wirtualny
extern char _kernel_physical_start[], _kernel_end[];

// --- Trzy podstawowe operacje na bitach ---
static void bit_set(unsigned int frame)   { frame_bitmap[frame / BITS_PER_WORD] |=  (1u << (frame % BITS_PER_WORD)); }
static void bit_clear(unsigned int frame) { frame_bitmap[frame / BITS_PER_WORD] &= ~(1u << (frame % BITS_PER_WORD)); }
static int  bit_test(unsigned int frame)  { return (frame_bitmap[frame / BITS_PER_WORD] >> (frame % BITS_PER_WORD)) & 1; }

// Oznacza jako wolne wszystkie ramki, które W CAŁOŚCI mieszczą się w obszarze [start, end)
static void release_region(unsigned long long start, unsigned long long end) {
    unsigned long long first = (start + PAGE_SIZE - 1) / PAGE_SIZE;   // Zaokrąglenie w górę
    unsigned long long last  = end / PAGE_SIZE;                       // Zaokrąglenie w dół
    // Jądro sięga do pamięci przez okno "adres fizyczny + 3 GB", które mieści 512 MB.
    // Ramek leżących wyżej na razie nie używamy.
    if (last > DIRECT_MAP_LIMIT / PAGE_SIZE) last = DIRECT_MAP_LIMIT / PAGE_SIZE;
    for (unsigned long long frame = first; frame < last && frame < MAX_FRAMES; frame++) {
        if (bit_test((unsigned int)frame)) {
            bit_clear((unsigned int)frame);
            total_frames++;
            free_frames++;
            if ((unsigned int)frame > highest_frame) highest_frame = (unsigned int)frame;
        }
    }
}

// Oznacza jako zajęte wszystkie ramki, których obszar [start, end) choćby dotyka
static void reserve_region(unsigned int start, unsigned int end) {
    unsigned int first = start / PAGE_SIZE;                           // Zaokrąglenie w dół
    unsigned int last  = (end + PAGE_SIZE - 1) / PAGE_SIZE;           // Zaokrąglenie w górę
    for (unsigned int frame = first; frame < last; frame++) {
        if (!bit_test(frame)) {
            bit_set(frame);
            free_frames--;
        }
    }
}

// Długość napisu (potrzebna, by zarezerwować pamięć pod napisami od GRUB-a)
static unsigned int text_length(const char* text) {
    unsigned int n = 0;
    while (text[n] != 0) n++;
    return n;
}

void pmm_init(MultibootInfo* mbi) {
    // 1. Na początek uznajemy, że WSZYSTKO jest zajęte. Bezpieczniej omyłkowo
    //    nie użyć wolnej ramki, niż omyłkowo rozdać cudzą.
    for (unsigned int i = 0; i < MAX_FRAMES / BITS_PER_WORD; i++) {
        frame_bitmap[i] = 0xFFFFFFFF;
    }

    // 2. Zwalniamy to, co mapa pamięci opisuje jako wolny RAM (typ 1).
    //    Adresy w strukturach GRUB-a są FIZYCZNE - czytamy je przez P2V().
    unsigned int offset = 0;
    while (offset < mbi->mmap_length) {
        MultibootMmapEntry* entry = (MultibootMmapEntry*)P2V(mbi->mmap_addr + offset);
        if (entry->type == 1) {
            release_region(entry->base, entry->base + entry->length);
        }
        offset += entry->size + sizeof(entry->size);
    }

    // 3. Z powrotem zajmujemy to, czego ruszać nie wolno (wszędzie adresy FIZYCZNE):
    //    a) pierwszy megabajt (zmienne BIOS-u, pamięć karty graficznej, drobiazgi GRUB-a)
    reserve_region(0, 0x100000);
    //    b) samo jądro: kod, dane i zmienne (w tym tę bitmapę!)
    reserve_region((unsigned int)_kernel_physical_start, V2P(_kernel_end));
    //    c) informacje od GRUB-a - nikt ich dla nas nie zarezerwował
    reserve_region(V2P(mbi), V2P(mbi) + sizeof(MultibootInfo));
    reserve_region(mbi->mmap_addr, mbi->mmap_addr + mbi->mmap_length);
    if (mbi->flags & MBI_FLAG_CMDLINE) {
        reserve_region(mbi->cmdline, mbi->cmdline + text_length((const char*)P2V(mbi->cmdline)) + 1);
    }

    //    d) moduły: pliki programów, które GRUB położył w pamięci tuż za jądrem.
    //       Bez tej rezerwacji zarządca rozdałby ich ramki i programy zostałyby zamazane.
    if ((mbi->flags & MBI_FLAG_MODS) && mbi->mods_count > 0) {
        MultibootModule* list = (MultibootModule*)P2V(mbi->mods_addr);
        reserve_region(mbi->mods_addr, mbi->mods_addr + mbi->mods_count * sizeof(MultibootModule));
        for (unsigned int i = 0; i < mbi->mods_count; i++) {
            reserve_region(list[i].mod_start, list[i].mod_end);
            reserve_region(list[i].string, list[i].string + text_length((const char*)P2V(list[i].string)) + 1);
        }
    }

    kprintf("Ramki: %u wszystkich (%u MB), %u wolnych (%u MB), jądro zajmuje %u KB\n",
            total_frames, total_frames / 256, free_frames, free_frames / 256,
            (V2P(_kernel_end) - (unsigned int)_kernel_physical_start) / 1024);
}

// Szukanie jednej wolnej ramki (bez zabezpieczeń - patrz pmm_alloc_frame niżej)
static unsigned int take_one_frame() {
    if (free_frames == 0) return 0;

    // Szukamy słowa bitmapy, w którym jest choć jeden bit zerowy. Zaczynamy od miejsca,
    // w którym ostatnio coś znaleźliśmy; po dojściu do końca zawracamy na początek.
    unsigned int words = MAX_FRAMES / BITS_PER_WORD;
    for (unsigned int n = 0; n < words; n++) {
        unsigned int w = (search_hint + n) % words;
        if (frame_bitmap[w] == 0xFFFFFFFF) continue;     // 32 zajęte ramki naraz - pomijamy

        for (unsigned int bit = 0; bit < BITS_PER_WORD; bit++) {
            if (!(frame_bitmap[w] & (1u << bit))) {
                unsigned int frame = w * BITS_PER_WORD + bit;
                bit_set(frame);
                free_frames--;
                search_hint = w;
                return frame * PAGE_SIZE;
            }
        }
    }
    return 0;
}

// Szukanie ciągu wolnych ramek (bez zabezpieczeń - patrz pmm_alloc_frames niżej)
static unsigned int take_frame_run(unsigned int count) {
    if (count == 0 || count > free_frames) return 0;

    // Szukamy 'count' wolnych ramek pod rząd. 'run' liczy, ile już mamy w bieżącym ciągu.
    unsigned int run = 0;
    for (unsigned int frame = 0; frame < MAX_FRAMES; frame++) {
        if (bit_test(frame)) {
            run = 0;                                      // Ciąg przerwany - liczymy od nowa
            continue;
        }
        run++;
        if (run == count) {
            unsigned int first = frame - count + 1;
            for (unsigned int f = first; f <= frame; f++) bit_set(f);
            free_frames -= count;
            return first * PAGE_SIZE;
        }
    }
    return 0;
}

// ZARZĄDCA DLA WIELU WĄTKÓW
// Bitmapa i licznik wolnych ramek są wspólne. Przydział to "znajdź zero, wpisz jedynkę" -
// gdyby dwa wątki zrobiły to naraz, mogłyby dostać TĘ SAMĄ ramkę. Stąd blokada.
unsigned int pmm_alloc_frame() {
    spin_lock(&pmm_lock);
    unsigned int frame = take_one_frame();
    spin_unlock(&pmm_lock);
    return frame;
}

unsigned int pmm_alloc_frames(unsigned int count) {
    spin_lock(&pmm_lock);
    unsigned int first = take_frame_run(count);
    spin_unlock(&pmm_lock);
    return first;
}

void pmm_free_frame(unsigned int address) {
    spin_lock(&pmm_lock);
    unsigned int frame = address / PAGE_SIZE;

    // Dwa błędy, których nie wolno puścić płazem
    if ((address % PAGE_SIZE) != 0) panic("pmm_free_frame: adres nie jest początkiem ramki");
    if (!bit_test(frame))           panic("pmm_free_frame: ta ramka już jest wolna (podwójne zwolnienie)");

    bit_clear(frame);
    free_frames++;
    if (frame / BITS_PER_WORD < search_hint) search_hint = frame / BITS_PER_WORD;
    spin_unlock(&pmm_lock);
}

void pmm_free_frames(unsigned int address, unsigned int count) {
    for (unsigned int i = 0; i < count; i++) {
        pmm_free_frame(address + i * PAGE_SIZE);
    }
}

unsigned int pmm_free_count()  { return free_frames; }
unsigned int pmm_total_count() { return total_frames; }

// (highest_frame + 1) * 4096 dla ostatniej ramki pod 4 GB dałoby 0 - stąd osobny przypadek
unsigned int pmm_highest_address() {
    if (highest_frame == MAX_FRAMES - 1) return 0xFFFFF000;
    return (highest_frame + 1) * PAGE_SIZE;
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

    unsigned int chain = 0;                 // Adres ostatnio przydzielonej ramki
    unsigned int lowest = 0xFFFFFFFF, highest = 0;
    for (unsigned int i = 0; i < wanted; i++) {
        unsigned int frame = pmm_alloc_frame();
        if (frame == 0) { errors++; break; }
        unsigned int* words = (unsigned int*)P2V(frame);    // Ramka to adres fizyczny!
        words[0] = chain;                   // Wskaźnik na poprzednią ramkę
        words[1] = frame ^ 0xCAFEBABE;      // Podpis
        chain = frame;
        if (frame < lowest) lowest = frame;
        if (frame > highest) highest = frame;
    }
    kprintf("      przydzielone: od %p do %p, wolnych zostało %u\n", lowest, highest, free_frames);

    // Idziemy po łańcuchu od końca: sprawdzamy podpis i oddajemy ramkę
    unsigned int released = 0;
    while (chain != 0) {
        unsigned int* words = (unsigned int*)P2V(chain);
        unsigned int previous = words[0];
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
