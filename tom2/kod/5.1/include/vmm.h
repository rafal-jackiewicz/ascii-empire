// --- PLIK: include/vmm.h ---
// Wielka Iluzja: stronicowanie, czyli zarządca pamięci wirtualnej (Virtual Memory Manager)
#ifndef VMM_H_INCLUDED
#define VMM_H_INCLUDED

// Bity wpisu w katalogu stron i w tablicy stron (dolne 12 bitów każdego wpisu)
#define PAGE_PRESENT   0x001     // Strona istnieje - bez tego bitu każdy dostęp to Page Fault
#define PAGE_WRITABLE  0x002     // Wolno do niej pisać
#define PAGE_USER      0x004     // Wolno jej dotykać programom użytkownika (przyda się w Części IV)

// Rozbiór adresu wirtualnego na trzy części: 10 + 10 + 12 bitów
#define PAGE_DIR_INDEX(address)    ((unsigned int)(address) >> 22)             // Numer wpisu w katalogu
#define PAGE_TABLE_INDEX(address)  (((unsigned int)(address) >> 12) & 0x3FF)   // Numer wpisu w tablicy
#define PAGE_OFFSET(address)       ((unsigned int)(address) & 0xFFF)           // Przesunięcie w stronie

// Buduje katalog stron i włącza stronicowanie.
// Cała pamięć RAM oraz bufor ramki dostają adresy wirtualne RÓWNE fizycznym.
void vmm_init(unsigned int framebuffer_address, unsigned int framebuffer_bytes);

// Sprawia, że strona pod adresem wirtualnym 'virtual_address' prowadzi do ramki
// 'physical_address'. Zwraca 1 albo 0, gdy zabrakło pamięci na tablicę stron.
int vmm_map(unsigned int virtual_address, unsigned int physical_address, unsigned int flags);

// Usuwa stronę z tablic. Od tej chwili dostęp do niej wywołuje Page Fault.
void vmm_unmap(unsigned int virtual_address);

// Tłumaczy adres wirtualny na fizyczny - tak, jak robi to procesor.
// Zwraca 1 i wpisuje wynik do *physical_address albo 0, gdy strony nie ma.
int vmm_translate(unsigned int virtual_address, unsigned int* physical_address);

unsigned int vmm_page_table_count();     // Ile tablic stron już utworzyliśmy

// Pokaz: jedna ramka widziana pod dwoma różnymi adresami wirtualnymi
void vmm_test_two_addresses();

#endif
