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

// ---------------------------------------------------------------------
// PLAN PRZESTRZENI ADRESOWEJ (4 GB adresów wirtualnych)
//   0x00000000 - 0xBFFFFFFF   pusto: miejsce dla przyszłych programów użytkownika
//   0xC0000000 - 0xDFFFFFFF   pamięć RAM "jak leci": adres wirtualny = fizyczny + 3 GB
//                             (tu mieszka jądro: kod, dane, stos)
//   0xE0000000 - 0xE03FFFFF   mapa świata: 4 MB adresów, ramki przydzielane dopiero
//                             przy pierwszym dotknięciu regionu ("Mgła Wojny")
//   0xE8000000 - 0xEBFFFFFF   sterta jądra: 64 MB adresów, rośnie w miarę potrzeb
//   0xF0000000 - ...          bufor ramki karty graficznej
//   0xF8000000 - 0xF83FFFFF   rejestry urządzeń mapowane w pamięci (MMIO), np. kontroler AHCI
// ---------------------------------------------------------------------
#define KERNEL_BASE       0xC0000000u    // Początek części adresów należącej do jądra
#define DIRECT_MAP_LIMIT  0x20000000u    // Tyle RAM-u (512 MB) mieści się w oknie 0xC0000000-0xDFFFFFFF
#define WORLD_BASE        0xE0000000u    // Wirtualny adres mapy świata
#define HEAP_BASE         0xE8000000u    // Wirtualny adres sterty jądra
#define HEAP_MAX_BYTES    0x04000000u    // Sterta może urosnąć najwyżej do 64 MB
#define FRAMEBUFFER_BASE  0xF0000000u    // Wirtualny adres bufora ramki
#define DEVICE_BASE       0xF8000000u    // Tu odwzorowujemy rejestry urządzeń (MMIO)
#define DEVICE_BYTES      0x00400000u    // 4 MB adresów na rejestry urządzeń

// Zamiana adresu fizycznego na wirtualny i z powrotem (tylko dla pamięci RAM z okna powyżej!)
#define P2V(physical)  ((unsigned int)(physical) + KERNEL_BASE)
#define V2P(virtual)   ((unsigned int)(virtual) - KERNEL_BASE)

// Buduje docelowy katalog stron i przełącza na niego procesor.
// Zwraca wirtualny adres bufora ramki.
unsigned int vmm_init(unsigned int framebuffer_physical, unsigned int framebuffer_bytes);

// ---------------------------------------------------------------------
// PRZESTRZENIE ADRESOWE (od rozdziału 10.1)
// Każdy program użytkownika ma własny katalog stron. Górna połowa (jądro) jest we wszystkich
// katalogach TA SAMA - wpisy wskazują te same tablice stron. Dolna połowa jest prywatna.
// "Przestrzeń adresową" oznaczamy adresem fizycznym ramki z jej katalogiem; 0 = przestrzeń jądra.
// ---------------------------------------------------------------------
unsigned int vmm_create_address_space();                    // Nowy katalog z kopią górnej połowy; 0 = brak pamięci
unsigned int vmm_destroy_address_space(unsigned int space); // Zwalnia całą dolną połowę i katalog; zwraca liczbę ramek
void vmm_switch_to(unsigned int space);                     // Wpisuje katalog do CR3 (jeśli nie jest już wczytany)

// To samo co vmm_map, ale we wskazanej przestrzeni adresowej (dla stron użytkownika)
int vmm_map_in(unsigned int space, unsigned int virtual_address, unsigned int physical_address, unsigned int flags);

// Tłumaczy adres we wskazanej przestrzeni (jądro zagląda w ten sposób do pamięci programów)
int vmm_translate_in(unsigned int space, unsigned int virtual_address, unsigned int* physical_address);

// Odwzorowuje rejestry urządzenia (obszar pamięci fizycznej, który NIE jest RAM-em) w przestrzeni
// jądra i zwraca ich adres wirtualny; 0 = zabrakło adresów.
unsigned int vmm_kernel_directory();         // Adres fizyczny katalogu stron jądra
unsigned int vmm_map_device(unsigned int physical_address, unsigned int size);

// Sprawia, że strona pod adresem wirtualnym 'virtual_address' prowadzi do ramki
// 'physical_address'. Zwraca 1 albo 0, gdy zabrakło pamięci na tablicę stron.
int vmm_map(unsigned int virtual_address, unsigned int physical_address, unsigned int flags);

// Usuwa stronę z tablic. Od tej chwili dostęp do niej wywołuje Page Fault.
void vmm_unmap(unsigned int virtual_address);
void vmm_remap_local_only(unsigned int virtual_address, unsigned int physical_address);    // Tylko dla pokazu "Plotka"

// Tłumaczy adres wirtualny na fizyczny - tak, jak robi to procesor.
// Zwraca 1 i wpisuje wynik do *physical_address albo 0, gdy strony nie ma.
int vmm_translate(unsigned int virtual_address, unsigned int* physical_address);

// Woła ją procedura wyjątku nr 14. Zwraca 1, jeśli błąd strony udało się naprawić
// (procesor może wtedy powtórzyć przerwany rozkaz), albo 0, gdy to prawdziwa awaria.
int vmm_handle_page_fault(unsigned int address, unsigned int error_code);

// Czy pod tym adresem - w przestrzeni adresowej, która jest TERAZ wczytana do CR3 -
// jest strona dostępna dla pierścienia 3 (przy write = 1: także do zapisu)?
int vmm_user_page_ok(unsigned int virtual_address, int write);

unsigned int vmm_page_table_count();     // Ile tablic stron już utworzyliśmy

// Pokaz: jedna ramka widziana pod dwoma różnymi adresami wirtualnymi
void vmm_test_two_addresses();

#endif
