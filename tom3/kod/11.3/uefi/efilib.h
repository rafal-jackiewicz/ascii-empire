// --- PLIK: uefi/efilib.h ---
// Podręczna biblioteczka programów UEFI: pisanie na ekran firmware i do dziennika.
#ifndef EFILIB_H_INCLUDED
#define EFILIB_H_INCLUDED

#include "efi.h"

void efilib_init(EFI_SYSTEM_TABLE* st);

// Jak kprintf w jądrze (%u %d %x %p %s %c, szerokość pola, minus = do lewej). Tekst trafia:
//   - na ekran firmware, przez usługę OutputString (po zamianie UTF-8 na UCS-2, bez polskich ogonków),
//   - a po wywołaniu efilib_console_off() - na port szeregowy COM1, do którego pisze też jądro.
void print(const char* format, ...) __attribute__((format(printf, 1, 2)));
void print16(const CHAR16* text);       // Napis w kodowaniu UEFI (np. nazwa producenta firmware)

// Po wywołaniu ExitBootServices ekranu firmware już nie ma: zostaje sam port szeregowy
void efilib_console_off(void);

#endif
