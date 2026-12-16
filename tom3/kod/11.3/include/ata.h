// --- PLIK: include/ata.h ---
#ifndef ATA_H_INCLUDED
#define ATA_H_INCLUDED

extern int dysk_gotowy;   // 1 = na złączu IDE Primary Master odpowiada dysk twardy

void ata_init();
int ata_lba_read(unsigned int lba, unsigned short* buffer);   // 1 = sukces
int ata_lba_write(unsigned int lba, unsigned short* buffer);  // 1 = sukces

#include "block.h"
extern BlockDevice ata_device;   // Dysk ATA jako urządzenie blokowe

#endif
