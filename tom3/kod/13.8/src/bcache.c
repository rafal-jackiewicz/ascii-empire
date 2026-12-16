// --- PLIK: src/bcache.c ---
// Pamięć Skryby: pamięć podręczna bloków.
// Dysk jest tysiące razy wolniejszy od pamięci RAM, a system plików w kółko czyta te same
// sektory (tablicę FAT, katalogi). Trzymamy więc ostatnio używane sektory w pamięci.
// Zapis też trafia najpierw do pamięci ("brudny" sektor) i dopiero później na dysk -
// dziesięć zmian tego samego sektora tablicy FAT kończy się jednym zapisem.

#include "kprintf.h"
#include "timer.h"
#include "task.h"
#include "sync.h"
#include "block.h"

#define CACHE_BLOCKS 256            // 256 sektorów = 128 KB pamięci

typedef struct {
    int valid;                      // 1 = w tym miejscu leży jakiś sektor
    int dirty;                      // 1 = treść zmieniona i jeszcze niezapisana na dysk
    unsigned int lba;               // Numer sektora
    unsigned int last_used;         // "Znaczek czasu" ostatniego użycia (im większy, tym świeższy)
    unsigned char data[BLOCK_SIZE];
} CachedBlock;

BlockDevice* disk = 0;

static CachedBlock cache[CACHE_BLOCKS];
static Mutex cache_mutex;           // Z pamięci podręcznej korzystają różne wątki (system plików i skryba)
static unsigned int clock_counter = 0;
static volatile int enabled = 1;
static BlockStats stats;

static void copy_block(void* destination, const void* source) {
    const unsigned int* from = (const unsigned int*)source;
    unsigned int* to = (unsigned int*)destination;
    for (int i = 0; i < BLOCK_SIZE / 4; i++) to[i] = from[i];
}

// PIECZĘĆ (rozdział 12.3). Dopóki system plików nie rozpozna dysku jako NASZEGO, żaden sektor
// nie może zostać zapisany - ani przez pamięć podręczną, ani z jej pominięciem. To jedyne dwa
// miejsca w jądrze, które wołają disk->write(), więc wystarczy pilnować ich obu.
// Po co aż tak? Bo na prawdziwym komputerze "dysk SATA" to dysk z czyimiś danymi.
static int writes_allowed = 0;
static unsigned int writes_refused = 0;

void bcache_allow_writes(int allowed) { writes_allowed = allowed; }
int bcache_writes_allowed() { return writes_allowed; }

static int refuse_write(unsigned int lba) {
    if (writes_refused++ == 0)
        kprintf("Pieczęć: odmawiam zapisu sektora %u - ten dysk nie został rozpoznany jako nasz\n", lba);
    return 0;
}

// Zapisuje brudny blok na dysk
static int flush_block(CachedBlock* block) {
    if (!block->valid || !block->dirty) return 1;
    if (!writes_allowed) return refuse_write(block->lba);
    stats.disk_writes++;
    if (!disk->write(block->lba, block->data)) return 0;
    block->dirty = 0;
    return 1;
}

// Znajduje blok o podanym numerze albo miejsce dla niego. Jeśli wszystkie miejsca są zajęte,
// wyrzuca NAJDAWNIEJ UŻYWANY blok (LRU, least recently used) - skoro długo nikt o niego
// nie pytał, pewnie nieprędko zapyta. Brudny blok przed wyrzuceniem zapisujemy na dysk.
static CachedBlock* find_block(unsigned int lba, int* found) {
    CachedBlock* victim = &cache[0];
    for (int i = 0; i < CACHE_BLOCKS; i++) {
        CachedBlock* block = &cache[i];
        if (block->valid && block->lba == lba) {
            *found = 1;
            block->last_used = ++clock_counter;
            return block;
        }
        // Kandydat do wyrzucenia: puste miejsce albo najstarszy znaczek czasu
        if (!block->valid) {
            if (victim->valid) victim = block;
        } else if (victim->valid && block->last_used < victim->last_used) {
            victim = block;
        }
    }
    *found = 0;
    if (!flush_block(victim)) return 0;
    victim->valid = 0;
    victim->lba = lba;
    victim->last_used = ++clock_counter;
    return victim;
}

int bcache_read(unsigned int lba, void* buffer) {
    if (disk == 0) return 0;
    mutex_lock(&cache_mutex);                       // Także 'enabled' czytamy pod muteksem (zmienia je F4)
    if (!enabled) {                                 // Pamięć podręczna wyłączona: prosto na dysk
        stats.misses++;
        stats.disk_reads++;
        int direct = disk->read(lba, buffer);
        mutex_unlock(&cache_mutex);
        return direct;
    }

    int found, ok = 1;
    CachedBlock* block = find_block(lba, &found);
    if (block == 0) {
        ok = 0;
    } else if (found) {
        stats.hits++;                               // Trafienie: dysk nie jest potrzebny
    } else {
        stats.misses++;
        stats.disk_reads++;
        ok = disk->read(lba, block->data);
        block->valid = ok;
        block->dirty = 0;
    }
    if (ok) copy_block(buffer, block->data);
    mutex_unlock(&cache_mutex);
    return ok;
}

int bcache_write(unsigned int lba, const void* buffer) {
    if (disk == 0) return 0;
    if (!writes_allowed) return refuse_write(lba);
    mutex_lock(&cache_mutex);
    stats.writes++;
    if (!enabled) {
        stats.disk_writes++;
        int direct = disk->write(lba, buffer);
        mutex_unlock(&cache_mutex);
        return direct;
    }

    int found;
    CachedBlock* block = find_block(lba, &found);
    if (block != 0) {
        // Zapis nie dotyka dysku: zmieniamy kopię w pamięci i oznaczamy ją jako brudną.
        // Nie musimy też wcześniej czytać sektora - i tak zastępujemy go w całości.
        copy_block(block->data, buffer);
        block->valid = 1;
        block->dirty = 1;
    }
    mutex_unlock(&cache_mutex);
    return block != 0;
}

void bcache_sync() {
    if (disk == 0) return;
    mutex_lock(&cache_mutex);
    for (int i = 0; i < CACHE_BLOCKS; i++) flush_block(&cache[i]);
    mutex_unlock(&cache_mutex);
    // Dysk też ma swój podręczny schowek. Prosimy, by przeniósł go na trwały nośnik.
    if (disk->flush) disk->flush();
}

void bcache_set_enabled(int on) {
    // Zrzut na dysk, unieważnienie i przełączenie to JEDNA czynność pod jednym zajęciem muteksu. Gdyby między
    // zrzutem a unieważnieniem inny wątek zdążył coś zapisać, jego blok przepadłby bez zapisu na dysk.
    mutex_lock(&cache_mutex);
    for (int i = 0; i < CACHE_BLOCKS; i++) {
        if (disk != 0) flush_block(&cache[i]);      // Nic nie może zostać tylko w pamięci
        cache[i].valid = 0;
    }
    enabled = on;
    mutex_unlock(&cache_mutex);
    if (disk != 0 && disk->flush) disk->flush();    // Jak w bcache_sync: także schowek samego dysku
    kprintf("[%u] Pamięć podręczna bloków: %s\n", global_ticks, on ? "WŁĄCZONA" : "WYŁĄCZONA");
}

int bcache_is_enabled() { return enabled; }

void bcache_get_stats(BlockStats* out) { *out = stats; }

void bcache_reset_stats() {
    stats.hits = stats.misses = stats.writes = stats.disk_reads = stats.disk_writes = 0;
}

// WĄTEK SKRYBY: raz na sekundę przepisuje na dysk wszystko, co czeka w pamięci.
// Dzięki niemu nagłe wyłączenie komputera kosztuje nas najwyżej sekundę pracy.
static void scribe_thread(void* arg) {
    (void)arg;
    while (1) {
        sleep(100);
        bcache_sync();
    }
}

void bcache_init() {
    mutex_init(&cache_mutex, "pamięć bloków");
    for (int i = 0; i < CACHE_BLOCKS; i++) {
        cache[i].valid = 0;
        cache[i].dirty = 0;
    }
    bcache_reset_stats();
    task_create("skryba", scribe_thread, 0);
}
