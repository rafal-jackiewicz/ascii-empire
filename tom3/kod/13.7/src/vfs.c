// --- PLIK: src/vfs.c ---
// Wspólny Język: wirtualny system plików.
// Ten plik nie wie nic o sektorach, klastrach ani modułach. Zna tylko tabelę
// "która ścieżka należy do którego systemu plików" i tablicę otwartych plików.

#include "kprintf.h"
#include "timer.h"
#include "heap.h"
#include "sync.h"
#include "block.h"
#include "vfs.h"

#define MAX_MOUNTS 4

static struct {
    const char* prefix;             // Na przykład "/dysk"
    int length;                     // Długość tego napisu
    FileSystem* fs;
} mounts[MAX_MOUNTS];
static int mount_count = 0;

static File files[VFS_MAX_FILES];   // Tablica wszystkich otwartych plików w systemie

// Jedna blokada na cały system plików. Operacje dyskowe trwają długo i wątek może
// w nich zasypiać, więc muteks, nie spinlock. To rozwiązanie proste i poprawne;
// jego ceną jest to, że dwa wątki nie mogą korzystać z plików jednocześnie.
static Mutex vfs_mutex;

void vfs_init() {
    mutex_init(&vfs_mutex, "system plików");
    for (int i = 0; i < VFS_MAX_FILES; i++) files[i].used = 0;
    mount_count = 0;
}

int vfs_mount(const char* prefix, FileSystem* fs) {
    if (mount_count == MAX_MOUNTS) return 0;
    int length = 0;
    while (prefix[length] != 0) length++;
    mounts[mount_count].prefix = prefix;
    mounts[mount_count].length = length;
    mounts[mount_count].fs = fs;
    mount_count++;
    kprintf("Pliki: system \"%s\" podpięty pod ścieżkę %s\n", fs->name, prefix);
    return 1;
}

// Znajduje system plików, do którego należy ścieżka, i zwraca jej resztę.
// "/dysk/SAVE1.SAV" -> system podpięty pod "/dysk", reszta "/SAVE1.SAV".
static FileSystem* resolve(const char* path, const char** rest) {
    for (int m = 0; m < mount_count; m++) {
        int i = 0;
        while (i < mounts[m].length && path[i] == mounts[m].prefix[i]) i++;
        if (i != mounts[m].length) continue;                // Początek się nie zgadza
        if (path[i] != 0 && path[i] != '/') continue;       // "/dyskietka" to nie "/dysk"
        *rest = (path[i] == 0) ? "/" : path + i;
        return mounts[m].fs;
    }
    return 0;
}

// Czy dwie ścieżki oznaczają ten sam plik? (FAT nie rozróżnia wielkich i małych liter.)
static int same_path(const char* a, const char* b) {
    for (; *a != 0 || *b != 0; a++, b++) {
        char x = *a, y = *b;
        if (x >= 'a' && x <= 'z') x -= 32;
        if (y >= 'a' && y <= 'z') y -= 32;
        if (x != y) return 0;
    }
    return 1;
}

// Czy ktoś ma ten plik otwarty w sposób, który nam przeszkadza? Czytać może wielu naraz;
// pisać - tylko jeden, i wtedy nikt inny nawet nie czyta. Wołać z zajętym vfs_mutex.
static int path_in_use(const char* path, int want_write) {
    for (int i = 0; i < VFS_MAX_FILES; i++) {
        if (!files[i].used || !same_path(files[i].path, path)) continue;
        if (want_write || (files[i].flags & O_WRITE)) return 1;
    }
    return 0;
}

int vfs_open(const char* path, int flags) {
    const char* rest;
    FileSystem* fs = resolve(path, &rest);
    if (fs == 0) return -1;

    mutex_lock(&vfs_mutex);
    // Plik otwarty do zapisu jest ZAJĘTY: nikt inny go nie otworzy, dopóki piszący go nie zamknie.
    // Bez tej zasady dwaj piszący mieliby dwie różne kopie "rozmiaru pliku" i jeden
    // zamazałby pracę drugiego (a jego klastry zostałyby na dysku jako bezpańskie).
    if (path_in_use(path, (flags & O_WRITE) != 0)) {
        mutex_unlock(&vfs_mutex);
        return -1;
    }
    int fd = -1;
    for (int i = 0; i < VFS_MAX_FILES; i++) {
        if (!files[i].used) { fd = i; break; }
    }
    if (fd >= 0) {
        File* file = &files[fd];
        int n = 0;
        while (path[n] != 0 && n < (int)sizeof(file->path) - 1) { file->path[n] = path[n]; n++; }
        file->path[n] = 0;
        file->fs = fs;
        file->flags = flags;
        file->position = 0;
        file->size = 0;
        // Tu VFS oddaje głos sterownikowi: wywołanie przez wskaźnik z tablicy funkcji.
        // Która funkcja naprawdę się wykona, zależy od tego, na jaki system plików trafiliśmy.
        if (fs->ops->open(fs, rest, flags, file)) file->used = 1;
        else fd = -1;
    }
    mutex_unlock(&vfs_mutex);
    return fd;
}

// Sprawdza deskryptor i zwraca wskaźnik na otwarty plik (albo 0)
static File* file_for(int fd) {
    if (fd < 0 || fd >= VFS_MAX_FILES || !files[fd].used) return 0;
    return &files[fd];
}

int vfs_read(int fd, void* buffer, unsigned int size) {
    File* file = file_for(fd);
    if (file == 0 || !(file->flags & O_READ)) return -1;
    mutex_lock(&vfs_mutex);
    int result = file->fs->ops->read(file, buffer, size);
    mutex_unlock(&vfs_mutex);
    return result;
}

int vfs_write(int fd, const void* buffer, unsigned int size) {
    File* file = file_for(fd);
    if (file == 0 || !(file->flags & O_WRITE) || file->fs->ops->write == 0) return -1;
    mutex_lock(&vfs_mutex);
    int result = file->fs->ops->write(file, buffer, size);
    mutex_unlock(&vfs_mutex);
    return result;
}

int vfs_close(int fd) {
    File* file = file_for(fd);
    if (file == 0) return -1;
    mutex_lock(&vfs_mutex);
    int was_written = (file->flags & O_WRITE) != 0;
    file->fs->ops->close(file);
    file->used = 0;
    mutex_unlock(&vfs_mutex);

    // Zamknięcie pliku, do którego pisano, to obietnica: "dane są bezpieczne".
    // Zrzucamy więc na dysk wszystko, co czeka w pamięci podręcznej.
    if (was_written) bcache_sync();
    return 0;
}

int vfs_size(int fd) {
    File* file = file_for(fd);
    return file == 0 ? -1 : (int)file->size;
}

int vfs_readdir(const char* path, int index, DirEntry* entry) {
    const char* rest;
    FileSystem* fs = resolve(path, &rest);
    if (fs == 0) return 0;
    mutex_lock(&vfs_mutex);
    int result = fs->ops->readdir(fs, rest, index, entry);
    mutex_unlock(&vfs_mutex);
    return result;
}

int vfs_unlink(const char* path) {
    const char* rest;
    FileSystem* fs = resolve(path, &rest);
    if (fs == 0 || fs->ops->unlink == 0) return 0;      // Ten system plików nie umie usuwać
    mutex_lock(&vfs_mutex);
    int result = path_in_use(path, 1) ? 0 : fs->ops->unlink(fs, rest);     // Otwartego pliku nie usuwamy
    mutex_unlock(&vfs_mutex);
    bcache_sync();
    return result;
}

int vfs_mkdir(const char* path) {
    const char* rest;
    FileSystem* fs = resolve(path, &rest);
    if (fs == 0 || fs->ops->mkdir == 0) return 0;
    mutex_lock(&vfs_mutex);
    int result = fs->ops->mkdir(fs, rest);
    mutex_unlock(&vfs_mutex);
    bcache_sync();
    return result;
}

void vfs_list(const char* path) {
    DirEntry entry;
    int count = 0;
    kprintf("[%u] Zawartość katalogu %s:\n", global_ticks, path);
    while (vfs_readdir(path, count, &entry)) {
        if (entry.is_directory) kprintf("      %-14s  <katalog>\n", entry.name);
        else                    kprintf("      %-14s %8u B\n", entry.name, entry.size);
        count++;
    }
    kprintf("      razem pozycji: %d\n", count);
}

unsigned char* vfs_load_file(const char* path, unsigned int* size) {
    int fd = vfs_open(path, O_READ);
    if (fd < 0) return 0;

    int length = vfs_size(fd);
    unsigned char* buffer = (length > 0) ? (unsigned char*)malloc(length) : 0;
    if (buffer != 0 && vfs_read(fd, buffer, length) != length) {
        free(buffer);
        buffer = 0;
    }
    vfs_close(fd);
    if (buffer != 0) *size = (unsigned int)length;
    return buffer;
}

// Wczytuje cały plik do pamięci ze sterty (do zwolnienia przez free). Zwraca 0, gdy pliku nie ma,
// jest pusty, większy niż 'max_size' albo urwał się w połowie. Wygodne dla małych plików czytanych
// w całości: obrazków, czcionek, dźwięków.
void* vfs_load(const char* path, unsigned int* size, unsigned int max_size) {
    int fd = vfs_open(path, O_READ);
    if (fd < 0) return 0;
    int length = vfs_size(fd);
    if (length <= 0 || (unsigned int)length > max_size) { vfs_close(fd); return 0; }
    unsigned char* data = (unsigned char*)malloc((unsigned int)length);
    if (data == 0) { vfs_close(fd); return 0; }
    int done = 0;
    while (done < length) {
        int got = vfs_read(fd, data + done, (unsigned int)(length - done));
        if (got <= 0) break;
        done += got;
    }
    vfs_close(fd);
    if (done != length) { free(data); return 0; }
    *size = (unsigned int)length;
    return data;
}
