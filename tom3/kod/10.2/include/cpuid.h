// --- PLIK: include/cpuid.h ---
// Pytania do procesora: kim jest i co umie (rozkaz CPUID)
#ifndef CPUID_H_INCLUDED
#define CPUID_H_INCLUDED

typedef struct {
    char vendor[13];            // Nazwa producenta, np. "GenuineIntel" albo "AuthenticAMD"
    char brand[49];             // Pełna nazwa modelu (jeśli procesor ją podaje)
    int long_mode;              // 1 = procesor umie tryb 64-bitowy
    int nx;                     // 1 = umie zakazać wykonywania kodu ze stron z danymi
    int huge_pages;             // 1 = umie strony o rozmiarze 1 GB
    int syscall;                // 1 = ma rozkazy SYSCALL i SYSRET
    int physical_bits;          // Ile bitów ma adres fizyczny (ile pamięci RAM da się zaadresować)
    int virtual_bits;           // Ile bitów ma adres wirtualny
} CpuFeatures;

extern CpuFeatures cpu_features;
void cpuid_init(void);          // Wypełnia cpu_features (wołać raz, przy starcie)
void cpuid_report(void);        // Rozkaz "procesor"

#endif
