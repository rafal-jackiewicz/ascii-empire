// --- PLIK: include/vmm.h ---
// Wielka Iluzja w 64 bitach: stronicowanie czteropoziomowe
#ifndef VMM_H_INCLUDED
#define VMM_H_INCLUDED

#include "types.h"

// Bity wpisu w tablicy stron (te same na wszystkich czterech poziomach)
#define PAGE_PRESENT   0x001     // Wpis jest ważny - bez tego bitu każdy dostęp to Page Fault
#define PAGE_WRITABLE  0x002     // Wolno pisać
#define PAGE_USER      0x004     // Wolno dotykać programom użytkownika (pierścień 3)
#define PAGE_HUGE      0x080     // Wpis nie wskazuje niższej tablicy, tylko od razu DUŻĄ stronę (2 MB)
// ZAKAZ WYKONYWANIA (NX, "No eXecute") to najwyższy, 63. bit wpisu: procesor odmówi wykonania
// rozkazu pobranego z takiej strony. Bit działa "na odwrót" (1 = zakaz), więc łatwo o nim zapomnieć.
// Dlatego nasze funkcje przyjmują flagę o odwrotnym znaczeniu: kto NIE poda PAGE_EXECUTE, dostaje
// stronę z zakazem. Wykonywalna jest tylko ta pamięć, o którą ktoś wyraźnie poprosił.
// ZAPIS ŁĄCZONY (rozdział 13.1). W zwykłym wpisie strony (4 KB) bit 7 nazywa się PAT i razem z dwoma
// innymi bitami wybiera jedną z ośmiu pozycji tablicy "sposobów buforowania" procesora (rejestr PAT).
// Pozycję nr 4 ustawiamy na "zapis łączony" (pat_init w vmm.c), a tę flagę dostaje pamięć ekranu.
// UWAGA: ta sama wartość co PAGE_HUGE - bo we wpisach wyższych poziomów bit 7 znaczy co innego.
// Wolno jej używać wyłącznie przy stronach 4 KB.
#define PAGE_WRITE_COMBINE 0x080
#define PAGE_EXECUTE   0x200     // (bit 9 wpisu procesor ignoruje - wolno nam w nim trzymać własną notatkę)
#define PAGE_NX_BIT    (1ull << 63)

// Wpis ma 64 bity. Adres ramki leży w bitach 12-51; dolne 12 bitów to flagi, a najwyższe
// (52-63) są zarezerwowane albo niosą dodatkowe prawa. Maska wycina sam adres.
#define PAGE_ADDRESS_MASK 0x000FFFFFFFFFF000ull

// ROZBIÓR ADRESU WIRTUALNEGO: 9 + 9 + 9 + 9 + 12 bitów = 48.
// Cztery numery wpisów (po jednym na poziom) i przesunięcie w stronie.
#define PML4_INDEX(address)  (((uptr)(address) >> 39) & 0x1FF)     // Poziom 4: jeden wpis = 512 GB
#define PDPT_INDEX(address)  (((uptr)(address) >> 30) & 0x1FF)     // Poziom 3: jeden wpis = 1 GB
#define PD_INDEX(address)    (((uptr)(address) >> 21) & 0x1FF)     // Poziom 2: jeden wpis = 2 MB
#define PT_INDEX(address)    (((uptr)(address) >> 12) & 0x1FF)     // Poziom 1: jeden wpis = 4 KB
#define PAGE_OFFSET(address) ((uptr)(address) & 0xFFF)

// ---------------------------------------------------------------------
// PLAN PRZESTRZENI ADRESOWEJ (256 TB adresów wirtualnych: 2 do potęgi 48)
//   0x0000000000000000 - 0x00007FFFFFFFFFFF   dolna połowa: programy użytkownika
//        (między połowami jest dziura: adresy "niekanoniczne", których procesor nie przyjmuje)
//   0xFFFF800000000000 - ...                  pamięć RAM "jak leci": wirtualny = fizyczny + KERNEL_BASE
//                                             (tu mieszka też samo jądro: kod, dane, stos)
//   0xFFFF900000000000                        mapa świata ("Mgła Wojny")
//   0xFFFFA00000000000                        sterta jądra
//   0xFFFFB00000000000                        bufor ramki karty graficznej
//   0xFFFFC00000000000                        rejestry urządzeń (MMIO)
//   0xFFFFD00000000000                        adresy do pokazów
// Każdy obszar zaczyna się na granicy 16 TB - ma własny wpis w tablicy najwyższego poziomu
// i tyle miejsca, że nigdy nie zderzy się z sąsiadem. W 32 bitach liczyliśmy megabajty adresów.
// ---------------------------------------------------------------------
#define KERNEL_BASE       0xFFFF800000000000ul
#define WORLD_BASE        0xFFFF900000000000ul
#define HEAP_BASE         0xFFFFA00000000000ul
#define HEAP_MAX_BYTES    0x04000000ul            // Sterta może urosnąć do 64 MB (na razie bez zmian)
int  pat_init(int allowed);     // Rejestr PAT tego procesora: pozycja 4 = zapis łączony. Zwraca 1, jeśli ustawiono
u64  pat_read();
extern int write_combine_on;    // 1 = pamięć ekranu jest mapowana z zapisem łączonym
#define FRAMEBUFFER_BASE  0xFFFFB00000000000ul
#define DEVICE_BASE       0xFFFFC00000000000ul
#define DEVICE_BYTES      0x00400000ul            // 4 MB adresów na rejestry urządzeń
#define DEMO_BASE         0xFFFFD00000000000ul
// Koniec dolnej połowy to 0x0000800000000000, ale programom oddajemy o jedną stronę mniej.
// Powód jest historyczny i groźny: rozkaz sysret, wracając pod adres niekanoniczny, zgłasza na
// procesorach Intela wyjątek JUŻ W PIERŚCIENIU 0 - ze stosem użytkownika. Rozkaz syscall stojący
// na samym końcu ostatniej strony miałby adres powrotu 0x0000800000000000. Skoro tej strony nigdy
// nie odwzorujemy, żaden rozkaz nie może się tam znaleźć.
#define USER_LIMIT        0x00007FFFFFFFF000ul    // Pierwszy adres, który NIE należy do programów
#define CANONICAL_HOLE    0x0000800000000000ul    // Tu zaczyna się "dziura" adresów niekanonicznych

// Zamiana adresu fizycznego na wirtualny i z powrotem (dla pamięci RAM z okna powyżej)
#define P2V(physical)  ((uptr)(physical) + KERNEL_BASE)
#define V2P(virtual)   ((uptr)(virtual) - KERNEL_BASE)

// Buduje docelowe tablice stron i przełącza na nie procesor. Zwraca wirtualny adres bufora ramki.
uptr vmm_init(uptr framebuffer_physical, unsigned int framebuffer_bytes);

// ---------------------------------------------------------------------
// PRZESTRZENIE ADRESOWE
// Każdy program ma własną tablicę najwyższego poziomu (PML4). Jej górna połowa (wpisy 256-511,
// jądro) jest we wszystkich przestrzeniach TA SAMA; dolna jest prywatna.
// "Przestrzeń adresową" oznaczamy adresem fizycznym ramki z jej PML4; 0 = przestrzeń jądra.
// ---------------------------------------------------------------------
uptr vmm_create_address_space();                    // Nowa PML4 z kopią górnej połowy; 0 = brak pamięci
unsigned int vmm_destroy_address_space(uptr space); // Zwalnia całą dolną połowę i PML4; zwraca liczbę ramek
void vmm_switch_to(uptr space);                     // Wpisuje PML4 do CR3 (jeśli nie jest już wczytana)

// To samo co vmm_map, ale we wskazanej przestrzeni adresowej (dla stron użytkownika)
int vmm_map_in(uptr space, uptr virtual_address, uptr physical_address, unsigned int flags);
// Tłumaczy adres we wskazanej przestrzeni (jądro zagląda w ten sposób do pamięci programów)
int vmm_translate_in(uptr space, uptr virtual_address, uptr* physical_address);

uptr vmm_kernel_directory();         // Adres fizyczny tablicy PML4 jądra
// Odwzorowuje rejestry urządzenia (pamięć fizyczną, która NIE jest RAM-em) w przestrzeni jądra
// i zwraca ich adres wirtualny; 0 = zabrakło adresów.
uptr vmm_map_device(uptr physical_address, unsigned int size);
// Jakie prawa (PAGE_WRITABLE, PAGE_USER, PAGE_EXECUTE) ma strona we wskazanej przestrzeni; 0 = strony nie ma
unsigned int vmm_page_flags_in(uptr space, uptr virtual_address);
int vmm_nx_enabled();               // 1 = procesor umie zakaz wykonywania i go włączyliśmy

// Sprawia, że strona pod adresem 'virtual_address' prowadzi do ramki 'physical_address'.
// Zwraca 1 albo 0, gdy zabrakło pamięci na tablice stron.
int vmm_map(uptr virtual_address, uptr physical_address, unsigned int flags);
// Usuwa stronę z tablic. Od tej chwili dostęp do niej wywołuje Page Fault.
void vmm_unmap(uptr virtual_address);
void vmm_remap_local_only(uptr virtual_address, uptr physical_address);    // Tylko dla pokazu "Plotka"

// Tłumaczy adres wirtualny na fizyczny - tak, jak robi to procesor.
// Zwraca 1 i wpisuje wynik do *physical_address albo 0, gdy strony nie ma.
int vmm_translate(uptr virtual_address, uptr* physical_address);

// Woła ją procedura wyjątku nr 14. Zwraca 1, jeśli błąd strony udało się naprawić
// (procesor może wtedy powtórzyć przerwany rozkaz), albo 0, gdy to prawdziwa awaria.
int vmm_handle_page_fault(uptr address, unsigned int error_code);

// Czy pod tym adresem - w przestrzeni adresowej, która jest TERAZ wczytana do CR3 -
// jest strona dostępna dla pierścienia 3 (przy write = 1: także do zapisu)?
int vmm_user_page_ok(uptr virtual_address, int write);

unsigned int vmm_page_table_count();     // Ile tablic stron (wszystkich poziomów) już utworzyliśmy

// Rozkaz "strona ADRES": wypisuje w dzienniku drogę procesora przez cztery poziomy tablic
void vmm_explain(uptr virtual_address);

// Pokaz: jedna ramka pod dwoma adresami wirtualnymi
void vmm_test_two_addresses();

#endif
