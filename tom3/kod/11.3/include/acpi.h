// --- PLIK: include/acpi.h ---
// Rada Starszych: tablice ACPI, z których system dowiaduje się, z czego zbudowany jest komputer
#ifndef ACPI_H_INCLUDED
#define ACPI_H_INCLUDED

// Wskaźnik główny (RSDP): jedyna struktura, której trzeba SZUKAĆ. Reszta jest od niej osiągalna.
typedef struct {
    char signature[8];              // Napis "RSD PTR " (ze spacją na końcu)
    unsigned char checksum;         // Suma wszystkich 20 bajtów tej struktury musi dać 0 (modulo 256)
    char oem_id[6];                 // Kto zbudował tablice
    unsigned char revision;         // 0 = ACPI 1.0, 2 lub więcej = nowsze (struktura jest wtedy dłuższa)
    unsigned int rsdt_address;      // Adres FIZYCZNY tablicy RSDT
    // Dalsze pola istnieją tylko wtedy, gdy revision >= 2 (ACPI 2.0 i nowsze)
    unsigned int length;            // Długość całej struktury
    unsigned long long xsdt_address;    // Adres FIZYCZNY tablicy XSDT - spisu z adresami 64-bitowymi
    unsigned char extended_checksum;
    unsigned char reserved[3];
} __attribute__((packed)) AcpiRsdp;

// Wspólny początek każdej tablicy ACPI (36 bajtów)
typedef struct {
    char signature[4];              // Rodzaj tablicy: "APIC", "FACP", "HPET"...
    unsigned int length;            // Długość całej tablicy razem z tym nagłówkiem
    unsigned char revision;
    unsigned char checksum;         // Suma wszystkich bajtów tablicy musi dać 0
    char oem_id[6];
    char oem_table_id[8];
    unsigned int oem_revision;
    unsigned int creator_id;
    unsigned int creator_revision;
} __attribute__((packed)) AcpiHeader;

// MADT (sygnatura "APIC"): spis procesorów i układów przerwań
typedef struct {
    AcpiHeader header;
    unsigned int local_apic_address;    // Adres FIZYCZNY rejestrów Local APIC
    unsigned int flags;                 // Bit 0: komputer ma też stare układy PIC
    // Dalej: wpisy o zmiennej długości (typ, długość, treść)
} __attribute__((packed)) AcpiMadt;

#define MADT_LOCAL_APIC  0      // Jeden procesor (rdzeń) i jego Local APIC
#define MADT_IO_APIC     1      // Układ I/O APIC
#define MADT_OVERRIDE    2      // "Ta linia przerwania jest podłączona inaczej, niż każe tradycja"
#define MADT_LAPIC_NMI   4      // Wejście przerwania niemaskowalnego

// FADT (sygnatura "FACP"): stałe adresy sprzętu, m.in. potrzebne do wyłączenia komputera
typedef struct {
    AcpiHeader header;
    unsigned int firmware_ctrl;
    unsigned int dsdt_address;          // Adres FIZYCZNY tablicy DSDT (opis urządzeń w języku AML)
    unsigned char reserved1;
    unsigned char preferred_pm_profile;
    unsigned short sci_interrupt;       // Linia przerwania, którą ACPI zgłasza zdarzenia
    unsigned int smi_command_port;
    unsigned char acpi_enable;
    unsigned char acpi_disable;
    unsigned char s4bios_request;
    unsigned char pstate_control;
    unsigned int pm1a_event_block;
    unsigned int pm1b_event_block;
    unsigned int pm1a_control_block;    // Port, do którego wpisuje się rozkaz uśpienia/wyłączenia
    unsigned int pm1b_control_block;
    unsigned int pm2_control_block;
    unsigned int pm_timer_block;        // Port licznika ACPI (3,579545 MHz)
} __attribute__((packed)) AcpiFadt;

#define ACPI_MAX_CPUS      16
#define ACPI_MAX_OVERRIDES 16

// To, co wyczytaliśmy z tablic i z czego skorzystają następne rozdziały
typedef struct {
    int present;                        // 1 = tablice znalezione i poprawne
    unsigned int table_count;

    unsigned int local_apic_address;    // Rejestry Local APIC (adres fizyczny)
    int has_legacy_pic;                 // 1 = są też stare układy PIC (trzeba je wyciszyć)
    unsigned int cpu_count;             // Ile procesorów (rdzeni) nadaje się do użytku
    unsigned char cpu_apic_id[ACPI_MAX_CPUS];

    unsigned int io_apic_address;       // Rejestry I/O APIC (adres fizyczny); 0 = brak
    unsigned char io_apic_id;
    unsigned int io_apic_gsi_base;      // Numer pierwszego wejścia tego układu

    unsigned int override_count;
    struct {
        unsigned char source_irq;       // Stary numer linii (jak w układzie PIC)
        unsigned int gsi;               // Wejście I/O APIC, do którego naprawdę jest podłączona
        unsigned short flags;           // Polaryzacja i sposób wyzwalania
    } overrides[ACPI_MAX_OVERRIDES];

    unsigned int hpet_address;          // Rejestry zegara HPET (adres fizyczny); 0 = brak
    unsigned int pm1a_control_port;     // Z tablicy FADT
    unsigned int pm_timer_port;
    unsigned int sci_interrupt;
    unsigned int dsdt_address;
    unsigned int dsdt_length;

    // Wyłączanie komputera (rozdział 1.4)
    unsigned int smi_command_port;      // Port, przez który prosi się BIOS o oddanie sterowania ACPI
    unsigned char acpi_enable_value;    // Co tam wpisać
    int s5_found;                       // 1 = znaleźliśmy w DSDT przepis na stan S5 ("wyłączony")
    unsigned short s5_type_a, s5_type_b;    // Wartości pola SLP_TYP dla obu rejestrów sterujących
    unsigned int pm1b_control_port;
} AcpiInfo;

extern AcpiInfo acpi;

void acpi_init();                       // Szuka tablic, sprawdza je i wypełnia strukturę 'acpi'
void acpi_report();                     // Wypisuje do dziennika, co znaleźliśmy (klawisz F8)

// Do którego wejścia I/O APIC podłączona jest stara linia przerwania o podanym numerze?
unsigned int acpi_irq_to_gsi(unsigned int irq);

// Wyłącza komputer. Jeśli się uda, z tej funkcji się nie wraca.
void acpi_shutdown();

#endif
