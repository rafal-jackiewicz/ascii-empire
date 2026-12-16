// --- PLIK: include/vfs.h ---
// Wspólny Język: wirtualny system plików (VFS).
// Reszta jądra zna tylko te kilka funkcji. To, czy plik leży na dysku w formacie FAT,
// czy jest modułem wczytanym przez GRUB, wiedzą wyłącznie sterowniki systemów plików.
#ifndef VFS_H_INCLUDED
#define VFS_H_INCLUDED
#include "types.h"

#include "sysnum.h"         // Tryby otwarcia (O_READ...) i struktura DirEntry: wspólne z programami użytkownika

#define VFS_MAX_FILES  32   // Tyle plików może być otwartych naraz w całym systemie

typedef struct File File;
typedef struct FileSystem FileSystem;

// "Umowa" między VFS a sterownikiem systemu plików: tablica wskaźników na funkcje.
// Każdy system plików dostarcza własny komplet. Ścieżki, które dostaje sterownik,
// są liczone od jego punktu montowania (np. "/SAVE1.SAV", nie "/dysk/SAVE1.SAV").
typedef struct {
    int  (*open)(FileSystem* fs, const char* path, int flags, File* file);     // 1 = udało się
    int  (*read)(File* file, void* buffer, unsigned int size);                 // Ile bajtów przeczytano
    int  (*write)(File* file, const void* buffer, unsigned int size);          // Ile bajtów zapisano
    void (*close)(File* file);
    int  (*readdir)(FileSystem* fs, const char* path, int index, DirEntry* entry);  // 1 = jest taka pozycja
    int  (*unlink)(FileSystem* fs, const char* path);                           // Usuń plik; 1 = udało się
    int  (*mkdir)(FileSystem* fs, const char* path);                            // Załóż katalog; 1 = udało się
} FileSystemOps;

struct FileSystem {
    const char* name;               // Nazwa do raportów ("fat16", "moduły")
    const FileSystemOps* ops;       // Komplet funkcji tego systemu plików
};

// Otwarty plik. Pola 'position' i 'size' prowadzi VFS wspólnie ze sterownikiem,
// a tablica 'data' należy w całości do sterownika (tam pamięta, gdzie plik leży).
struct File {
    int used;                       // 1 = to miejsce w tablicy jest zajęte
    FileSystem* fs;                 // Który system plików obsługuje ten plik
    int flags;                      // Tryb otwarcia (O_READ, O_WRITE...)
    unsigned int position;          // Od którego bajtu nastąpi następny odczyt lub zapis
    unsigned int size;              // Rozmiar pliku w bajtach
    unsigned int data[6];           // Notatki sterownika (liczby)
    const void* pointer;            // Notatka sterownika będąca ADRESEM (osobno: adres nie mieści się w unsigned int)
    char path[64];                  // Pełna ścieżka - po niej poznajemy, że dwa wątki chcą tego samego pliku
};

extern FileSystem modfs;         // System plików z modułów GRUB-a (plik modfs.c)

void vfs_init();
int  vfs_mount(const char* prefix, FileSystem* fs);     // Podpina system plików pod ścieżkę, np. "/dysk"

// Interfejs dla reszty jądra. "Deskryptor" to mała liczba - numer miejsca w tablicy otwartych plików.
int  vfs_open(const char* path, int flags);             // Zwraca deskryptor albo -1
int  vfs_read(int fd, void* buffer, unsigned int size); // Zwraca liczbę przeczytanych bajtów albo -1
int  vfs_write(int fd, const void* buffer, unsigned int size);
int  vfs_close(int fd);
void* vfs_load(const char* path, unsigned int* size, unsigned int max_size);   // Cały plik do pamięci (zwalnia free)
int  vfs_size(int fd);                                  // Rozmiar otwartego pliku albo -1
int  vfs_readdir(const char* path, int index, DirEntry* entry);    // 1 = jest pozycja nr 'index'
int  vfs_unlink(const char* path);                      // Usuwa plik; 1 = udało się
int  vfs_mkdir(const char* path);                       // Zakłada katalog; 1 = udało się

void vfs_list(const char* path);                        // Wypisuje zawartość katalogu do dziennika
unsigned char* vfs_load_file(const char* path, unsigned int* size);    // Cały plik do pamięci z malloc; 0 = błąd

#endif
