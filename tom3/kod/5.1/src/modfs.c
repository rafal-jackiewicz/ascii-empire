// --- PLIK: src/modfs.c ---
// Najprostszy system plików świata: moduły wczytane przez GRUB udają pliki.
// Tylko do odczytu, jeden katalog, a "dysk" to po prostu pamięć RAM.
// Dzięki niemu program "/boot/wedrowiec" otwiera się dokładnie tak samo jak plik z dysku.

#include "modules.h"
#include "vfs.h"

static int modfs_open(FileSystem* fs, const char* path, int flags, File* file) {
    (void)fs;
    if (flags & (O_WRITE | O_CREATE)) return 0;         // Modułów nie da się zmieniać
    const Module* module = module_find(path + 1);       // Pomijamy początkowy ukośnik
    if (module == 0) return 0;
    file->size = module->size;
    file->data[0] = (unsigned int)module->data;         // Notatka sterownika: gdzie leżą bajty
    return 1;
}

static int modfs_read(File* file, void* buffer, unsigned int size) {
    const unsigned char* source = (const unsigned char*)file->data[0];
    unsigned char* destination = (unsigned char*)buffer;
    unsigned int count = 0;
    while (count < size && file->position < file->size) {
        destination[count++] = source[file->position++];
    }
    return (int)count;
}

static void modfs_close(File* file) {
    (void)file;                                         // Nie ma czego sprzątać
}

static int modfs_readdir(FileSystem* fs, const char* path, int index, DirEntry* entry) {
    (void)fs;
    if (path[0] != '/' || path[1] != 0) return 0;       // Jest tylko katalog główny
    const Module* module = module_at(index);
    if (module == 0) return 0;
    int i = 0;
    while (module->name[i] != 0 && i < VFS_NAME_MAX - 1) { entry->name[i] = module->name[i]; i++; }
    entry->name[i] = 0;
    entry->size = module->size;
    entry->is_directory = 0;
    return 1;
}

// Komplet funkcji tego systemu plików. Zapisu, usuwania i zakładania katalogów nie ma - stąd zera.
static const FileSystemOps modfs_ops = { modfs_open, modfs_read, 0, modfs_close, modfs_readdir, 0, 0 };

FileSystem modfs = { "moduły", &modfs_ops };
