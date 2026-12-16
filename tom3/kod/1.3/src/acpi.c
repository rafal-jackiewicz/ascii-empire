// --- PLIK: src/acpi.c ---
// Rada Starszych: czytanie tablic ACPI.
// Do tej pory zakładaliśmy, że komputer wygląda jak IBM PC z 1981 roku: zegar pod portem 0x40,
// klawiatura na linii 1, jeden procesor. Tablice ACPI mówią, jak jest NAPRAWDĘ - przygotował je
// BIOS, a my musimy je tylko znaleźć i przeczytać.

#include "kprintf.h"
#include "timer.h"
#include "vmm.h"
#include "acpi.h"

AcpiInfo acpi;

// Suma kontrolna: wszystkie bajty tablicy dodane do siebie muszą dać zero (z pominięciem przeniesień)
static int checksum_ok(const void* data, unsigned int length) {
    const unsigned char* bytes = (const unsigned char*)data;
    unsigned char sum = 0;
    for (unsigned int i = 0; i < length; i++) sum += bytes[i];
    return sum == 0;
}

static int same_signature(const char* a, const char* b, int length) {
    for (int i = 0; i < length; i++) if (a[i] != b[i]) return 0;
    return 1;
}

// Szuka napisu "RSD PTR " w podanym kawałku pamięci (adresy FIZYCZNE z pierwszego megabajta).
// Wskaźnik główny zawsze leży na granicy 16 bajtów - nie trzeba sprawdzać każdego adresu.
static AcpiRsdp* scan_for_rsdp(unsigned int start, unsigned int end) {
    for (unsigned int address = start; address + sizeof(AcpiRsdp) <= end; address += 16) {
        AcpiRsdp* candidate = (AcpiRsdp*)P2V(address);
        if (same_signature(candidate->signature, "RSD PTR ", 8) && checksum_ok(candidate, 20)) return candidate;
    }
    return 0;
}

// Standard podaje dwa miejsca, w których BIOS może zostawić wskaźnik główny
static AcpiRsdp* find_rsdp() {
    // 1. Pierwszy kilobajt obszaru EBDA. Jego adres (jako numer segmentu) BIOS zapisuje pod 0x40E.
    unsigned int ebda = (unsigned int)(*(unsigned short*)P2V(0x40E)) << 4;
    if (ebda >= 0x80000 && ebda < 0xA0000) {
        AcpiRsdp* found = scan_for_rsdp(ebda, ebda + 1024);
        if (found) return found;
    }
    // 2. Pamięć ROM BIOS-u: od 0xE0000 do końca pierwszego megabajta
    return scan_for_rsdp(0xE0000, 0x100000);
}

// Tablice leżą w pamięci, którą mapa pamięci opisuje jako "dane ACPI", a nie zwykły RAM - nie ma
// ich więc w naszym oknie. Odwzorowujemy je tak jak rejestry urządzeń. Najpierw sam nagłówek
// (żeby poznać długość), potem całość.
static AcpiHeader* map_table(unsigned int physical_address) {
    AcpiHeader* header = (AcpiHeader*)vmm_map_device(physical_address, sizeof(AcpiHeader));
    if (header == 0) return 0;
    unsigned int length = header->length;
    if (length < sizeof(AcpiHeader) || length > 0x100000) return 0;     // Podejrzana długość - nie ufamy
    AcpiHeader* table = (AcpiHeader*)vmm_map_device(physical_address, length);
    if (table == 0 || !checksum_ok(table, length)) return 0;
    return table;
}

// MADT: po stałym początku idą wpisy o zmiennej długości. Każdy zaczyna się od dwóch bajtów:
// rodzaj i długość. Nieznane rodzaje po prostu przeskakujemy - dlatego długość jest w każdym wpisie.
static void parse_madt(AcpiMadt* madt) {
    acpi.local_apic_address = madt->local_apic_address;
    acpi.has_legacy_pic = madt->flags & 1;

    unsigned char* entry = (unsigned char*)madt + sizeof(AcpiMadt);
    unsigned char* end = (unsigned char*)madt + madt->header.length;
    while (entry + 2 <= end) {
        unsigned char type = entry[0], length = entry[1];
        if (length < 2 || entry + length > end) break;          // Zepsuty wpis: dalej nie idziemy

        if (type == MADT_LOCAL_APIC && length >= 8) {
            unsigned int flags = *(unsigned int*)(entry + 4);
            // Bit 0: procesor włączony i gotowy do pracy
            if ((flags & 1) && acpi.cpu_count < ACPI_MAX_CPUS) acpi.cpu_apic_id[acpi.cpu_count++] = entry[3];
        } else if (type == MADT_IO_APIC && length >= 12) {
            if (acpi.io_apic_address == 0) {                    // Bierzemy pierwszy; komputery PC mają zwykle jeden
                acpi.io_apic_id = entry[2];
                acpi.io_apic_address = *(unsigned int*)(entry + 4);
                acpi.io_apic_gsi_base = *(unsigned int*)(entry + 8);
            }
        } else if (type == MADT_OVERRIDE && length >= 10) {
            if (acpi.override_count < ACPI_MAX_OVERRIDES) {
                acpi.overrides[acpi.override_count].source_irq = entry[3];
                acpi.overrides[acpi.override_count].gsi = *(unsigned int*)(entry + 4);
                acpi.overrides[acpi.override_count].flags = *(unsigned short*)(entry + 8);
                acpi.override_count++;
            }
        }
        entry += length;
    }
}

static void parse_fadt(AcpiFadt* fadt) {
    acpi.pm1a_control_port = fadt->pm1a_control_block;
    acpi.pm_timer_port = fadt->pm_timer_block;
    acpi.sci_interrupt = fadt->sci_interrupt;
    acpi.dsdt_address = fadt->dsdt_address;
    AcpiHeader* dsdt = map_table(fadt->dsdt_address);
    if (dsdt != 0) acpi.dsdt_length = dsdt->length;
}

void acpi_init() {
    AcpiRsdp* rsdp = find_rsdp();
    if (rsdp == 0) {
        kprintf("ACPI: nie znaleziono wskaźnika głównego (RSDP) - zostajemy przy założeniach z 1981 roku\n");
        return;
    }
    kprintf("ACPI: wskaźnik główny pod adresem fizycznym %p, wersja %u, producent \"%c%c%c%c%c%c\"\n",
            V2P(rsdp), rsdp->revision, rsdp->oem_id[0], rsdp->oem_id[1], rsdp->oem_id[2], rsdp->oem_id[3], rsdp->oem_id[4], rsdp->oem_id[5]);

    // RSDT: nagłówek, a za nim po prostu lista 32-bitowych adresów pozostałych tablic
    AcpiHeader* rsdt = map_table(rsdp->rsdt_address);
    if (rsdt == 0 || !same_signature(rsdt->signature, "RSDT", 4)) {
        kprintf("ACPI: tablica RSDT pod %p jest uszkodzona\n", rsdp->rsdt_address);
        return;
    }
    unsigned int count = (rsdt->length - sizeof(AcpiHeader)) / 4;
    unsigned int* addresses = (unsigned int*)((unsigned char*)rsdt + sizeof(AcpiHeader));

    kprintf("ACPI: spis tablic (RSDT pod %p) ma %u pozycji:\n", rsdp->rsdt_address, count);
    for (unsigned int i = 0; i < count; i++) {
        AcpiHeader* table = map_table(addresses[i]);
        if (table == 0) {
            kprintf("      %p  (tablica uszkodzona - pomijam)\n", addresses[i]);
            continue;
        }
        acpi.table_count++;
        kprintf("      %p  %c%c%c%c  %5u bajtów\n", addresses[i],
                table->signature[0], table->signature[1], table->signature[2], table->signature[3], table->length);

        if (same_signature(table->signature, "APIC", 4)) parse_madt((AcpiMadt*)table);
        else if (same_signature(table->signature, "FACP", 4)) parse_fadt((AcpiFadt*)table);
        else if (same_signature(table->signature, "HPET", 4)) {
            // Adres rejestrów zegara HPET leży 44 bajty od początku tablicy
            acpi.hpet_address = *(unsigned int*)((unsigned char*)table + 44);
        }
    }
    acpi.present = (acpi.cpu_count > 0 && acpi.local_apic_address != 0);
    acpi_report();
}

unsigned int acpi_irq_to_gsi(unsigned int irq) {
    for (unsigned int i = 0; i < acpi.override_count; i++) {
        if (acpi.overrides[i].source_irq == irq) return acpi.overrides[i].gsi;
    }
    return irq;         // Brak wpisu = linia podłączona "po staremu", pod wejście o tym samym numerze
}

void acpi_report() {
    if (!acpi.present) {
        kprintf("[%u] ACPI: brak tablic\n", global_ticks);
        return;
    }
    kprintf("[%u] ACPI: co wiemy o tym komputerze\n", global_ticks);
    kprintf("      procesory: %u (numery APIC:", acpi.cpu_count);
    for (unsigned int i = 0; i < acpi.cpu_count; i++) kprintf(" %u", acpi.cpu_apic_id[i]);
    kprintf(")\n");
    kprintf("      Local APIC: rejestry pod adresem fizycznym %p; stare układy PIC: %s\n",
            acpi.local_apic_address, acpi.has_legacy_pic ? "są" : "brak");
    if (acpi.io_apic_address) kprintf("      I/O APIC nr %u: rejestry pod %p, wejścia od numeru %u\n", acpi.io_apic_id, acpi.io_apic_address, acpi.io_apic_gsi_base);
    for (unsigned int i = 0; i < acpi.override_count; i++) {
        kprintf("      wyjątek: stara linia %u jest podłączona do wejścia %u (flagi %p)\n",
                acpi.overrides[i].source_irq, acpi.overrides[i].gsi, acpi.overrides[i].flags);
    }
    if (acpi.hpet_address) kprintf("      zegar HPET: rejestry pod %p\n", acpi.hpet_address);
    kprintf("      wyłączanie: port sterujący %p, licznik ACPI pod portem %p, przerwanie ACPI na linii %u\n",
            acpi.pm1a_control_port, acpi.pm_timer_port, acpi.sci_interrupt);
    kprintf("      opis urządzeń (DSDT): %u bajtów pod adresem %p\n", acpi.dsdt_length, acpi.dsdt_address);
}
