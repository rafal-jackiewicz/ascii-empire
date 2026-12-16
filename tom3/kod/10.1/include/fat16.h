// --- PLIK: include/fat16.h ---
#ifndef FAT16_H_INCLUDED
#define FAT16_H_INCLUDED

#include "vfs.h"

extern int fat_gotowy;          // 1 = na dysku jest poprawny wolumin FAT16
extern FileSystem fat16_fs;     // System plików FAT16 gotowy do podpięcia w VFS

void init_fat16();              // Czyta sektor rozruchowy dysku i sprawdza, czy to FAT16

#endif
