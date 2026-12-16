// --- PLIK: uefi/hello.c ---
// Pierwszy program UEFI: przedstawia się i wypytuje oprogramowanie układowe o komputer.
//
// To NIE jest jeszcze nasze jądro ani jego program ładujący. To zwykły program, który
// oprogramowanie układowe (firmware) wczytuje z pliku \EFI\BOOT\BOOTX64.EFI i uruchamia.
// Różnice wobec świata BIOS-u, w którym zaczynaliśmy tom 1:
//   - startujemy od razu w trybie 64-bitowym, ze stronicowaniem i ze stosem,
//   - nie ma przerwań BIOS-u (int 0x10, int 0x13): są tabele wskaźników na funkcje w C,
//   - plik programu ma format PE32+ (ten sam co programy Windows), a nie "goły" sektor 512 bajtów.

#include "efi.h"
#include "efilib.h"

static const char* memory_type_names[EfiMaxMemoryType] = {
    "zarezerwowana", "kod programu rozruchowego", "dane programu rozruchowego",
    "kod usług rozruchowych", "dane usług rozruchowych", "kod usług stałych", "dane usług stałych",
    "WOLNA", "uszkodzona", "tablice ACPI", "ACPI NVS", "rejestry urządzeń", "porty urządzeń",
    "kod PAL", "pamięć trwała"
};

static void report_firmware(EFI_SYSTEM_TABLE* st) {
    print("Oprogramowanie układowe: ");
    print16(st->FirmwareVendor);
    print(", wersja %u.%u; specyfikacja UEFI %u.%u\n",
          st->FirmwareRevision >> 16, st->FirmwareRevision & 0xFFFF,
          st->Hdr.Revision >> 16, (st->Hdr.Revision & 0xFFFF) / 10);
}

static void report_memory(EFI_SYSTEM_TABLE* st) {
    // Mapa pamięci ma zmienną wielkość. Pytamy dwa razy: najpierw z pustym buforem (firmware
    // odpowiada "za mały" i mówi, ile potrzeba), potem z buforem właściwej wielkości.
    UINTN size = 0, key = 0, descriptor_size = 0;
    UINT32 version = 0;
    st->BootServices->GetMemoryMap(&size, 0, &key, &descriptor_size, &version);
    size += 8 * descriptor_size;            // Zapas: samo przydzielenie bufora zmienia mapę!
    EFI_MEMORY_DESCRIPTOR* map = 0;
    if (EFI_IS_ERROR(st->BootServices->AllocatePool(EfiLoaderData, size, (void**)&map))) {
        print("Mapa pamięci: nie udało się przydzielić bufora\n");
        return;
    }
    EFI_STATUS status = st->BootServices->GetMemoryMap(&size, map, &key, &descriptor_size, &version);
    if (EFI_IS_ERROR(status)) { print("Mapa pamięci: błąd %x\n", (UINT32)status); return; }

    UINT64 pages[EfiMaxMemoryType] = { 0 };
    UINT64 highest = 0;
    UINTN count = size / descriptor_size;
    for (UINTN i = 0; i < count; i++) {
        // Opisy mogą być dłuższe niż nasza struktura - krok wyznacza descriptor_size, nie sizeof
        EFI_MEMORY_DESCRIPTOR* d = (EFI_MEMORY_DESCRIPTOR*)((UINT8*)map + i * descriptor_size);
        if (d->Type < EfiMaxMemoryType) pages[d->Type] += d->NumberOfPages;
        UINT64 end = d->PhysicalStart + d->NumberOfPages * 4096;
        if (d->Type == EfiConventionalMemory && end > highest) highest = end;
    }
    print("Mapa pamięci: %u obszarów (opis jednego ma %u bajtów)\n", (UINT32)count, (UINT32)descriptor_size);
    for (int type = 0; type < EfiMaxMemoryType; type++) {
        if (pages[type] == 0) continue;
        print("  %8u KB  %s\n", (UINT32)(pages[type] * 4), memory_type_names[type]);
    }
    print("  wolna pamięć sięga adresu %p\n", (void*)(highest - 1));
    st->BootServices->FreePool(map);
}

static void report_graphics(EFI_SYSTEM_TABLE* st) {
    EFI_GUID gop_guid = EFI_GRAPHICS_OUTPUT_PROTOCOL_GUID;
    EFI_GRAPHICS_OUTPUT_PROTOCOL* gop = 0;
    // "Czy ktoś w tym komputerze oferuje usługę o takim identyfikatorze?"
    if (EFI_IS_ERROR(st->BootServices->LocateProtocol(&gop_guid, 0, (void**)&gop)) || gop == 0) {
        print("Grafika: brak protokołu GOP\n");
        return;
    }
    print("Grafika (GOP): %u trybów, teraz tryb %u: %ux%u, bufor ramki pod adresem %p (%u KB)\n",
          gop->Mode->MaxMode, gop->Mode->Mode, gop->Mode->Info->HorizontalResolution, gop->Mode->Info->VerticalResolution,
          (void*)gop->Mode->FrameBufferBase, (UINT32)(gop->Mode->FrameBufferSize / 1024));
    print("  piksel: %s\n",
          gop->Mode->Info->PixelFormat == PixelBlueGreenRedReserved8BitPerColor ? "32 bity, bajty w kolejności niebieski-zielony-czerwony" :
          gop->Mode->Info->PixelFormat == PixelRedGreenBlueReserved8BitPerColor ? "32 bity, bajty w kolejności czerwony-zielony-niebieski" :
          gop->Mode->Info->PixelFormat == PixelBitMask ? "układ opisany maskami" : "bez bufora ramki");
    print("  tryby:");
    for (UINT32 mode = 0; mode < gop->Mode->MaxMode; mode++) {
        UINTN info_size = 0;
        EFI_GRAPHICS_OUTPUT_MODE_INFORMATION* info = 0;
        if (EFI_IS_ERROR(gop->QueryMode(gop, mode, &info_size, &info))) continue;
        if (mode % 6 == 0) print("\n   ");
        print(" %4ux%-4u", info->HorizontalResolution, info->VerticalResolution);
    }
    print("\n");
}

static int same_guid(const EFI_GUID* a, const EFI_GUID* b) {
    const UINT8* x = (const UINT8*)a;
    const UINT8* y = (const UINT8*)b;
    for (int i = 0; i < 16; i++) if (x[i] != y[i]) return 0;
    return 1;
}

static void report_tables(EFI_SYSTEM_TABLE* st) {
    EFI_GUID acpi20 = EFI_ACPI_20_TABLE_GUID, acpi10 = EFI_ACPI_10_TABLE_GUID;
    print("Tablice konfiguracyjne: %u\n", (UINT32)st->NumberOfTableEntries);
    for (UINTN i = 0; i < st->NumberOfTableEntries; i++) {
        EFI_CONFIGURATION_TABLE* t = &st->ConfigurationTable[i];
        // Pod BIOS-em wskaźnika RSDP szukaliśmy, przeczesując pamięć między 0xE0000 a 0xFFFFF.
        // Tutaj firmware po prostu podaje jego adres.
        if (same_guid(&t->VendorGuid, &acpi20)) print("  ACPI 2.0: wskaźnik główny (RSDP) pod adresem %p\n", t->VendorTable);
        if (same_guid(&t->VendorGuid, &acpi10)) print("  ACPI 1.0: wskaźnik główny (RSDP) pod adresem %p\n", t->VendorTable);
    }
}

// Tu zaczyna się program. Firmware przekazuje dwie rzeczy: uchwyt naszego programu
// i adres tabeli systemowej - od niej dojdziemy do wszystkiego innego.
EFI_STATUS EFIAPI efi_main(EFI_HANDLE image, EFI_SYSTEM_TABLE* st) {
    (void)image;
    efilib_init(st);
    st->ConOut->ClearScreen(st->ConOut);
    print("=== ASCII Empire: pierwszy program UEFI ===\n");

    // W jakim stanie zastaliśmy procesor? Odpowiedź: dokładnie w takim, do jakiego w rozdziale 10.2
    // dochodziliśmy pięcioma krokami w asemblerze.
    UINT64 cr0, cr3, cr4;
    UINT16 cs;
    __asm__ volatile("mov %%cr0, %0" : "=r" (cr0));
    __asm__ volatile("mov %%cr3, %0" : "=r" (cr3));
    __asm__ volatile("mov %%cr4, %0" : "=r" (cr4));
    __asm__ volatile("mov %%cs, %0" : "=r" (cs));
    UINT64 flags;
    __asm__ volatile("pushfq\n popq %0" : "=r" (flags));
    print("Procesor: tryb 64-bitowy (wskaźnik ma %u bajtów), pierścień %u, stronicowanie %s, tablice stron pod %p\n",
          (UINT32)sizeof(void*), cs & 3, (cr0 >> 31) & 1 ? "włączone" : "wyłączone", (void*)cr3);
    print("Przerwania: %s (bit IF rejestru flag)\n", (flags >> 9) & 1 ? "włączone" : "wyłączone");
    print("Ten program leży pod adresem %p\n", (void*)efi_main);

    report_firmware(st);
    report_memory(st);
    report_graphics(st);
    report_tables(st);

    print("Koniec raportu. Procesor zostaje zatrzymany.\n");
    // Firmware uzbraja "psa łańcuchowego": program, który przez 5 minut nie odda sterowania,
    // zostanie przerwany. Wyłączamy go, bo zamierzamy stać tu w nieskończoność.
    st->BootServices->SetWatchdogTimer(0, 0, 0, 0);
    while (1) __asm__ volatile("hlt");
    return EFI_SUCCESS;
}
