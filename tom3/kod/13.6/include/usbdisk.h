// --- PLIK: include/usbdisk.h ---
// Butelka z listem (rozdział 13.2): pamięć USB jako dysk i dziennik jądra zapisywany na pamięć
#ifndef USBDISK_H
#define USBDISK_H
#include "usb.h"

int  usbdisk_attach(UsbDevice* device);     // 1 = to pamięć masowa i przejęliśmy ją
void usbdisk_detach(UsbDevice* device);
int  usbdisk_read(unsigned int lba, unsigned int count, void* data);    // Najwyżej 8 sektorów naraz; 0 = dobrze
void usbdisk_flush();                       // Rozkaz "dziennik zapisz": dopisz dziennik na pamięć teraz
void usbdisk_report();

#endif
