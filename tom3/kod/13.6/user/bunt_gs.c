// --- PLIK: user/bunt_gs.c ---
// Buntownik siódmy: majstruje przy rejestrze GS, licząc na to, że jądro mu zaufa.
// Jądro odnajduje swoje dane właśnie przez GS (patrz syscall_entry w interrupts.asm).
// Gdyby używało przy tym wartości, którą zostawił w GS program, wystarczyłoby ją podmienić,
// żeby jądro sięgnęło po "swój" stos pod adres wybrany przez napastnika.
#include "ae.h"

int main(void) {
    ae_log("Podmieniam rejestr GS i wołam jądro obiema drogami.");
    for (int i = 0; i < 1000; i++) {
        // Załadowanie selektora do GS zeruje bazę GS programu (rozkaz dozwolony w pierścieniu 3)
        __asm__ volatile("mov %0, %%gs" : : "r" ((unsigned short)0x1B));
        if (syscall(SYS_TICKS, 0, 0, 0) < 0) return 1;
        __asm__ volatile("mov %0, %%gs" : : "r" ((unsigned short)0));
        if (syscall_int80(SYS_TICKS, 0, 0, 0) < 0) return 1;
    }
    ae_log("Jądro odpowiedziało 2000 razy. Mój GS nic go nie obchodzi.");
    return 0;
}
