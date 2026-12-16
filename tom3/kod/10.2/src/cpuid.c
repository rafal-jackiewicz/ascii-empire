// --- PLIK: src/cpuid.c ---
// Rozkaz CPUID: jedyny sposób, by program dowiedział się, na jakim procesorze działa.
// Do rejestru EAX wpisujemy numer pytania ("liść"), w EAX, EBX, ECX i EDX dostajemy odpowiedź.

#include "cpuid.h"
#include "timer.h"
#include "kprintf.h"

CpuFeatures cpu_features;

static void cpuid(unsigned int leaf, unsigned int* a, unsigned int* b, unsigned int* c, unsigned int* d) {
    unsigned int eax = leaf, ebx = 0, ecx = 0, edx = 0;
    __asm__ volatile("cpuid" : "+a" (eax), "=b" (ebx), "+c" (ecx), "=d" (edx));
    *a = eax; *b = ebx; *c = ecx; *d = edx;
}

static void copy4(char* text, unsigned int value) {
    for (int i = 0; i < 4; i++) text[i] = (char)(value >> (i * 8));
}

void cpuid_init(void) {
    unsigned int a, b, c, d;
    // Liść 0: największy numer zwykłego pytania i nazwa producenta - 12 liter w rejestrach EBX, EDX, ECX
    cpuid(0, &a, &b, &c, &d);
    copy4(cpu_features.vendor, b); copy4(cpu_features.vendor + 4, d); copy4(cpu_features.vendor + 8, c);
    cpu_features.vendor[12] = 0;

    // Pytania "rozszerzone" mają numery od 0x80000000. Najpierw: do którego numeru wolno pytać.
    cpuid(0x80000000, &a, &b, &c, &d);
    unsigned int highest = a;
    if (highest >= 0x80000001) {
        cpuid(0x80000001, &a, &b, &c, &d);
        cpu_features.syscall    = (d >> 11) & 1;
        cpu_features.nx         = (d >> 20) & 1;
        cpu_features.huge_pages = (d >> 26) & 1;
        cpu_features.long_mode  = (d >> 29) & 1;        // Bit 29: "Long Mode" - na niego czekamy
    }
    if (highest >= 0x80000004) {                        // Nazwa modelu: 48 znaków w trzech liściach po 16
        for (unsigned int leaf = 0; leaf < 3; leaf++) {
            cpuid(0x80000002 + leaf, &a, &b, &c, &d);
            copy4(cpu_features.brand + leaf * 16, a); copy4(cpu_features.brand + leaf * 16 + 4, b);
            copy4(cpu_features.brand + leaf * 16 + 8, c); copy4(cpu_features.brand + leaf * 16 + 12, d);
        }
        cpu_features.brand[48] = 0;
    }
    cpu_features.physical_bits = 32;
    cpu_features.virtual_bits = 32;
    if (highest >= 0x80000008) {                        // Szerokości adresów: fizycznego w bitach 0-7, wirtualnego w 8-15
        cpuid(0x80000008, &a, &b, &c, &d);
        cpu_features.physical_bits = (int)(a & 0xFF);
        cpu_features.virtual_bits = (int)((a >> 8) & 0xFF);
    }
}

void cpuid_report(void) {
    const char* brand = cpu_features.brand;
    while (*brand == ' ') brand++;                      // Nazwa bywa dosunięta spacjami do prawej
    kprintf("[%u] Procesor: %s, \"%s\"\n", global_ticks, cpu_features.vendor, brand[0] ? brand : "(bez nazwy modelu)");
    kprintf("      tryb 64-bitowy: %s; zakaz wykonywania danych (NX): %s; strony 1 GB: %s; SYSCALL/SYSRET: %s\n",
            cpu_features.long_mode ? "TAK" : "nie", cpu_features.nx ? "tak" : "nie", cpu_features.huge_pages ? "tak" : "nie", cpu_features.syscall ? "tak" : "nie");
    kprintf("      adres fizyczny %d bitów, wirtualny %d bitów; to jądro: %d-bitowe (wskaźnik ma %d bajtów)\n",
            cpu_features.physical_bits, cpu_features.virtual_bits, (int)sizeof(void*) * 8, (int)sizeof(void*));
}
