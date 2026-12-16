// --- PLIK: src/acpi.c ---
// Rada Starszych: czytanie tablic ACPI.
// Do tej pory zakładaliśmy, że komputer wygląda jak IBM PC z 1981 roku: zegar pod portem 0x40,
// klawiatura na linii 1, jeden procesor. Tablice ACPI mówią, jak jest NAPRAWDĘ - przygotował je
// BIOS, a my musimy je tylko znaleźć i przeczytać.

#include "io.h"
#include "kprintf.h"
#include "timer.h"
#include "vmm.h"
#include "acpi.h"
#include "bootinfo.h"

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
static AcpiHeader* map_table(uptr physical_address) {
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

// Szuka w tablicy DSDT przepisu na stan S5, czyli "komputer wyłączony".
// DSDT zawiera program w języku AML - maszynowym języku ACPI, do którego potrzebny jest cały
// interpreter. My idziemy na skróty, znanym i powszechnie stosowanym w małych systemach sposobem:
// szukamy w bajtach nazwy "_S5_" i odczytujemy stojącą za nią parę liczb. Wygląda to tak:
//     08 '_' 'S' '5' '_' 12 <długość> <ile elementów> [0A] <typ A> [0A] <typ B> ...
// (08 = "nazwa", 12 = "pakiet", 0A = "następny bajt to liczba"). Jeśli wzór się nie zgadza - rezygnujemy.
static void find_s5(const unsigned char* dsdt, unsigned int length) {
    for (unsigned int i = sizeof(AcpiHeader) + 2; i + 12 < length; i++) {
        if (dsdt[i] != '_' || dsdt[i + 1] != 'S' || dsdt[i + 2] != '5' || dsdt[i + 3] != '_') continue;
        int named = dsdt[i - 1] == 0x08 || (dsdt[i - 2] == 0x08 && dsdt[i - 1] == '\\');
        if (!named || dsdt[i + 4] != 0x12) continue;

        const unsigned char* p = dsdt + i + 5;
        p += ((*p & 0xC0) >> 6) + 2;            // Przeskakujemy zakodowaną długość pakietu i liczbę elementów
        if (*p == 0x0A) p++;
        acpi.s5_type_a = *p++;
        if (*p == 0x0A) p++;
        acpi.s5_type_b = *p;
        acpi.s5_found = 1;
        return;
    }
}

static void parse_fadt(AcpiFadt* fadt) {
    acpi.pm1a_control_port = fadt->pm1a_control_block;
    acpi.pm_timer_port = fadt->pm_timer_block;
    acpi.sci_interrupt = fadt->sci_interrupt;
    acpi.dsdt_address = fadt->dsdt_address;
    AcpiHeader* dsdt = map_table(fadt->dsdt_address);
    if (dsdt != 0) {
        acpi.dsdt_length = dsdt->length;
        find_s5((const unsigned char*)dsdt, dsdt->length);
    }
    acpi.smi_command_port = fadt->smi_command_port;
    acpi.acpi_enable_value = fadt->acpi_enable;
    acpi.pm1b_control_port = fadt->pm1b_control_block;
}

void acpi_init() {
    // Skąd wziąć wskaźnik główny? Firmware UEFI podaje jego adres wprost (nasz program ładujący
    // przepisał go do Listu Polecającego). Pod BIOS-em trzeba go wyszukać w pamięci po sygnaturze.
    AcpiRsdp* rsdp;
    uptr rsdp_physical;
    if (boot_info.acpi_rsdp != 0) {
        rsdp_physical = boot_info.acpi_rsdp;
        rsdp = (AcpiRsdp*)vmm_map_device(rsdp_physical, sizeof(AcpiRsdp));
        if (rsdp != 0 && !(same_signature(rsdp->signature, "RSD PTR ", 8) && checksum_ok(rsdp, 20))) rsdp = 0;
    } else {
        rsdp = find_rsdp();
        rsdp_physical = rsdp ? V2P(rsdp) : 0;
    }
    if (rsdp == 0) {
        kprintf("ACPI: nie znaleziono wskaźnika głównego (RSDP) - zostajemy przy założeniach z 1981 roku\n");
        return;
    }
    kprintf("ACPI: wskaźnik główny pod adresem fizycznym %p (%s), wersja %u, producent \"%c%c%c%c%c%c\"\n",
            (void*)rsdp_physical, boot_info.acpi_rsdp != 0 ? "podał go program rozruchowy" : "znaleziony w pamięci BIOS-u",
            rsdp->revision, rsdp->oem_id[0], rsdp->oem_id[1], rsdp->oem_id[2], rsdp->oem_id[3], rsdp->oem_id[4], rsdp->oem_id[5]);

    // Spis tablic istnieje w dwóch wydaniach: RSDT z adresami 32-bitowymi (ACPI 1.0) i XSDT
    // z 64-bitowymi (od ACPI 2.0). Nowsze firmware może trzymać tablice powyżej 4 GB, a wtedy
    // do RSDT się nie mieszczą - dlatego wolimy XSDT, jeśli jest.
    AcpiHeader* list = 0;
    unsigned int entry_size = 4;
    uptr list_physical = rsdp->rsdt_address;
    if (rsdp->revision >= 2 && rsdp->xsdt_address != 0) {
        list = map_table(rsdp->xsdt_address);
        if (list != 0 && same_signature(list->signature, "XSDT", 4)) { entry_size = 8; list_physical = rsdp->xsdt_address; }
        else list = 0;
    }
    if (list == 0) {
        list = map_table(rsdp->rsdt_address);
        if (list == 0 || !same_signature(list->signature, "RSDT", 4)) {
            kprintf("ACPI: spis tablic pod %p jest uszkodzony\n", (void*)(uptr)rsdp->rsdt_address);
            return;
        }
    }
    unsigned int count = (unsigned int)((list->length - sizeof(AcpiHeader)) / entry_size);
    unsigned char* entries = (unsigned char*)list + sizeof(AcpiHeader);

    kprintf("ACPI: spis tablic (%s pod %p) ma %u pozycji:\n", entry_size == 8 ? "XSDT" : "RSDT", (void*)list_physical, count);
    for (unsigned int i = 0; i < count; i++) {
        // Adresy w spisie nie są wyrównane (nagłówek ma 36 bajtów), więc składamy je z bajtów
        uptr address = 0;
        for (unsigned int byte = 0; byte < entry_size; byte++) address |= (uptr)entries[i * entry_size + byte] << (8 * byte);
        AcpiHeader* table = map_table(address);
        if (table == 0) {
            kprintf("      %p  (tablica uszkodzona - pomijam)\n", (void*)address);
            continue;
        }
        acpi.table_count++;
        kprintf("      %p  %c%c%c%c  %5u bajtów\n", (void*)address,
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

// WYŁĄCZENIE KOMPUTERA
// Rejestr sterujący PM1 ma dwa pola, które nas obchodzą: SLP_TYP (bity 10-12: do jakiego stanu
// przejść) i SLP_EN (bit 13: "zrób to teraz"). Wartość SLP_TYP dla stanu "wyłączony" jest inna
// w każdym komputerze - dlatego trzeba ją było wyczytać z DSDT.
void acpi_shutdown() {
    if (!acpi.present || !acpi.s5_found || acpi.pm1a_control_port == 0) {
        kprintf("ACPI: nie wiem, jak wyłączyć ten komputer (brak przepisu na stan S5)\n");
        return;
    }
    // Bit 0 rejestru (SCI_EN) mówi, czy sprzętem zarządza już system (1), czy jeszcze BIOS (0).
    // W drugim przypadku prosimy BIOS o oddanie sterowania i czekamy, aż to potwierdzi.
    if ((port_word_in(acpi.pm1a_control_port) & 1) == 0 && acpi.smi_command_port != 0 && acpi.acpi_enable_value != 0) {
        port_byte_out(acpi.smi_command_port, acpi.acpi_enable_value);
        for (int i = 0; i < 3000000 && (port_word_in(acpi.pm1a_control_port) & 1) == 0; i++) { }
    }
    kprintf("ACPI: wyłączam komputer (port 0x%08x, SLP_TYP = %u, SLP_EN)\n", acpi.pm1a_control_port, acpi.s5_type_a);
    port_word_out(acpi.pm1a_control_port, (acpi.s5_type_a << 10) | (1 << 13));
    if (acpi.pm1b_control_port != 0) port_word_out(acpi.pm1b_control_port, (acpi.s5_type_b << 10) | (1 << 13));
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
    kprintf("      Local APIC: rejestry pod adresem fizycznym 0x%08x; stare układy PIC: %s\n",
            acpi.local_apic_address, acpi.has_legacy_pic ? "są" : "brak");
    if (acpi.io_apic_address) kprintf("      I/O APIC nr %u: rejestry pod 0x%08x, wejścia od numeru %u\n", acpi.io_apic_id, acpi.io_apic_address, acpi.io_apic_gsi_base);
    for (unsigned int i = 0; i < acpi.override_count; i++) {
        kprintf("      wyjątek: stara linia %u jest podłączona do wejścia %u (flagi 0x%08x)\n",
                acpi.overrides[i].source_irq, acpi.overrides[i].gsi, acpi.overrides[i].flags);
    }
    if (acpi.hpet_address) kprintf("      zegar HPET: rejestry pod 0x%08x\n", acpi.hpet_address);
    kprintf("      wyłączanie: port sterujący 0x%08x, licznik ACPI pod portem 0x%08x, przerwanie ACPI na linii %u\n",
            acpi.pm1a_control_port, acpi.pm_timer_port, acpi.sci_interrupt);
    kprintf("      opis urządzeń (DSDT): %u bajtów pod adresem 0x%08x\n", acpi.dsdt_length, acpi.dsdt_address);
    if (acpi.s5_found) kprintf("      przepis na wyłączenie (stan S5): SLP_TYP = %u\n", acpi.s5_type_a);
    else               kprintf("      przepisu na wyłączenie (stan S5) nie znaleziono\n");
}
