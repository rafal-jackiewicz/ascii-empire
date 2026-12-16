// --- PLIK: uefi/efi.h ---
// Słownik UEFI: tyle definicji ze specyfikacji, ile potrzebują nasze programy rozruchowe.
// Niczego tu nie wymyśliliśmy - każda struktura, kolejność pól i każdy identyfikator (GUID)
// pochodzą ze specyfikacji UEFI. Pełne zestawy takich nagłówków (gnu-efi, EDK II) liczą setki
// plików; my przepisujemy tylko to, czego dotykamy, żeby było widać, że nie ma w tym magii.
#ifndef EFI_H_INCLUDED
#define EFI_H_INCLUDED

// Typy podstawowe. UEFI na procesorach x86-64 pracuje w trybie 64-bitowym, więc "liczba
// naturalnej wielkości" (UINTN) ma 8 bajtów.
typedef unsigned char      UINT8;
typedef unsigned short     UINT16;
typedef unsigned int       UINT32;
typedef unsigned long long UINT64;
typedef unsigned long long UINTN;
typedef unsigned short     CHAR16;      // Napisy UEFI to UCS-2: dwa bajty na znak
typedef UINTN              EFI_STATUS;
typedef void*              EFI_HANDLE;  // "Uchwyt": nieprzezroczysty numer obiektu (urządzenia, programu)

// UMOWA WYWOŁAŃ. Funkcje UEFI przyjmują argumenty tak, jak ustalił Microsoft dla Windows x64
// (pierwsze cztery w RCX, RDX, R8, R9), a nie tak jak nasze jądro (RDI, RSI, RDX, RCX...).
// Atrybut ms_abi każe kompilatorowi użyć tej umowy przy każdym wywołaniu przez wskaźnik.
#define EFIAPI __attribute__((ms_abi))

// Wynik funkcji: zero to sukces, błędy mają ustawiony najwyższy bit
#define EFI_SUCCESS             0
#define EFI_ERROR_BIT           0x8000000000000000ull
#define EFI_BUFFER_TOO_SMALL    (EFI_ERROR_BIT | 5)
#define EFI_NOT_READY           (EFI_ERROR_BIT | 6)      // "Jeszcze nic nie ma" (np. nikt nie nacisnął klawisza)
#define EFI_NOT_FOUND           (EFI_ERROR_BIT | 14)
#define EFI_IS_ERROR(status)    (((status) & EFI_ERROR_BIT) != 0)

// GUID: 128-bitowy identyfikator. UEFI nie zna "numerów usług" - każdy rodzaj usługi
// (protokół) ma własny GUID i po nim się go szuka.
typedef struct {
    UINT32 Data1;
    UINT16 Data2;
    UINT16 Data3;
    UINT8  Data4[8];
} EFI_GUID;

#define EFI_GRAPHICS_OUTPUT_PROTOCOL_GUID     { 0x9042a9de, 0x23dc, 0x4a38, { 0x96, 0xfb, 0x7a, 0xde, 0xd0, 0x80, 0x51, 0x6a } }
#define EFI_LOADED_IMAGE_PROTOCOL_GUID        { 0x5b1b31a1, 0x9562, 0x11d2, { 0x8e, 0x3f, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b } }
#define EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID  { 0x964e5b22, 0x6459, 0x11d2, { 0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b } }
#define EFI_FILE_INFO_GUID                    { 0x09576e92, 0x6d3f, 0x11d2, { 0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b } }
#define EFI_ACPI_20_TABLE_GUID                { 0x8868e871, 0xe4f1, 0x11d3, { 0xbc, 0x22, 0x00, 0x80, 0xc7, 0x3c, 0x88, 0x81 } }
#define EFI_ACPI_10_TABLE_GUID                { 0xeb9d2d30, 0x2d88, 0x11d3, { 0x9a, 0x16, 0x00, 0x90, 0x27, 0x3f, 0xc1, 0x4d } }

// Każda duża tabela UEFI zaczyna się takim nagłówkiem
typedef struct {
    UINT64 Signature;
    UINT32 Revision;            // Wersja specyfikacji: starsze 16 bitów to numer główny
    UINT32 HeaderSize;
    UINT32 CRC32;
    UINT32 Reserved;
} EFI_TABLE_HEADER;

// ---------------------------------------------------------------------
// KONSOLA TEKSTOWA (Simple Text Output Protocol)
// ---------------------------------------------------------------------
struct EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL;
typedef struct EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL {
    void* Reset;
    EFI_STATUS (EFIAPI *OutputString)(struct EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL* This, CHAR16* String);
    void* TestString;
    void* QueryMode;
    void* SetMode;
    void* SetAttribute;
    EFI_STATUS (EFIAPI *ClearScreen)(struct EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL* This);
    void* SetCursorPosition;
    void* EnableCursor;
    void* Mode;
} EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL;

// ---------------------------------------------------------------------
// KLAWIATURA (Simple Text Input Protocol)
// ---------------------------------------------------------------------
typedef struct {
    UINT16 ScanCode;            // Klawisze bez znaku (strzałki, Esc, F1...); 0 dla zwykłych
    CHAR16 UnicodeChar;         // Znak; 0 dla klawiszy specjalnych. Enter to znak 13.
} EFI_INPUT_KEY;

struct EFI_SIMPLE_TEXT_INPUT_PROTOCOL;
typedef struct EFI_SIMPLE_TEXT_INPUT_PROTOCOL {
    EFI_STATUS (EFIAPI *Reset)(struct EFI_SIMPLE_TEXT_INPUT_PROTOCOL* This, UINT8 ExtendedVerification);
    // Nie czeka: jeśli nikt niczego nie nacisnął, zwraca EFI_NOT_READY
    EFI_STATUS (EFIAPI *ReadKeyStroke)(struct EFI_SIMPLE_TEXT_INPUT_PROTOCOL* This, EFI_INPUT_KEY* Key);
    void* WaitForKey;
} EFI_SIMPLE_TEXT_INPUT_PROTOCOL;

// ---------------------------------------------------------------------
// MAPA PAMIĘCI
// ---------------------------------------------------------------------
// Rodzaje obszarów pamięci (pole Type opisu obszaru)
#define EfiReservedMemoryType       0
#define EfiLoaderCode               1       // Kod programu rozruchowego (czyli nasz)
#define EfiLoaderData               2       // Jego dane - i wszystko, co sam przydzielił
#define EfiBootServicesCode         3       // Kod usług rozruchowych: po ExitBootServices do wzięcia
#define EfiBootServicesData         4
#define EfiRuntimeServicesCode      5       // Usługi, które działają także PO starcie systemu - nie ruszać
#define EfiRuntimeServicesData      6
#define EfiConventionalMemory       7       // Zwykła wolna pamięć
#define EfiUnusableMemory           8
#define EfiACPIReclaimMemory        9       // Tablice ACPI
#define EfiACPIMemoryNVS            10
#define EfiMemoryMappedIO           11
#define EfiMemoryMappedIOPortSpace  12
#define EfiPalCode                  13
#define EfiPersistentMemory         14
#define EfiMaxMemoryType            15

typedef struct {
    UINT32 Type;
    UINT32 Padding;
    UINT64 PhysicalStart;
    UINT64 VirtualStart;
    UINT64 NumberOfPages;       // Strony po 4 KB
    UINT64 Attribute;
} EFI_MEMORY_DESCRIPTOR;

// Sposoby przydziału stron (pierwszy argument AllocatePages)
#define AllocateAnyPages    0       // Gdziekolwiek
#define AllocateMaxAddress  1       // Gdziekolwiek, byle nie wyżej niż podany adres
#define AllocateAddress     2       // Dokładnie pod podanym adresem

// ---------------------------------------------------------------------
// USŁUGI ROZRUCHOWE (Boot Services)
// Tabela wskaźników na funkcje. Liczy się KOLEJNOŚĆ: funkcję wybiera się po miejscu w tabeli.
// Te, których nie używamy, zapisujemy jako "void*" - muszą tu być, żeby następne trafiły na swoje miejsca.
// ---------------------------------------------------------------------
typedef struct {
    EFI_TABLE_HEADER Hdr;
    void* RaiseTPL;
    void* RestoreTPL;
    EFI_STATUS (EFIAPI *AllocatePages)(UINT32 Type, UINT32 MemoryType, UINTN Pages, UINT64* Memory);
    EFI_STATUS (EFIAPI *FreePages)(UINT64 Memory, UINTN Pages);
    EFI_STATUS (EFIAPI *GetMemoryMap)(UINTN* MemoryMapSize, EFI_MEMORY_DESCRIPTOR* MemoryMap, UINTN* MapKey,
                                      UINTN* DescriptorSize, UINT32* DescriptorVersion);
    EFI_STATUS (EFIAPI *AllocatePool)(UINT32 PoolType, UINTN Size, void** Buffer);
    EFI_STATUS (EFIAPI *FreePool)(void* Buffer);
    void* CreateEvent;
    void* SetTimer;
    void* WaitForEvent;
    void* SignalEvent;
    void* CloseEvent;
    void* CheckEvent;
    void* InstallProtocolInterface;
    void* ReinstallProtocolInterface;
    void* UninstallProtocolInterface;
    EFI_STATUS (EFIAPI *HandleProtocol)(EFI_HANDLE Handle, EFI_GUID* Protocol, void** Interface);
    void* Reserved;
    void* RegisterProtocolNotify;
    void* LocateHandle;
    void* LocateDevicePath;
    void* InstallConfigurationTable;
    void* LoadImage;
    void* StartImage;
    void* Exit;
    void* UnloadImage;
    EFI_STATUS (EFIAPI *ExitBootServices)(EFI_HANDLE ImageHandle, UINTN MapKey);
    void* GetNextMonotonicCount;
    EFI_STATUS (EFIAPI *Stall)(UINTN Microseconds);
    EFI_STATUS (EFIAPI *SetWatchdogTimer)(UINTN Timeout, UINT64 WatchdogCode, UINTN DataSize, CHAR16* WatchdogData);
    void* ConnectController;
    void* DisconnectController;
    void* OpenProtocol;
    void* CloseProtocol;
    void* OpenProtocolInformation;
    void* ProtocolsPerHandle;
    void* LocateHandleBuffer;
    EFI_STATUS (EFIAPI *LocateProtocol)(EFI_GUID* Protocol, void* Registration, void** Interface);
    void* InstallMultipleProtocolInterfaces;
    void* UninstallMultipleProtocolInterfaces;
    void* CalculateCrc32;
    void* CopyMem;
    void* SetMem;
    void* CreateEventEx;
} EFI_BOOT_SERVICES;

// ---------------------------------------------------------------------
// TABELA SYSTEMOWA: korzeń wszystkiego. Jej adres dostaje funkcja efi_main.
// ---------------------------------------------------------------------
typedef struct {
    EFI_GUID VendorGuid;
    void* VendorTable;
} EFI_CONFIGURATION_TABLE;

typedef struct {
    EFI_TABLE_HEADER Hdr;
    CHAR16* FirmwareVendor;                             // Kto napisał to oprogramowanie układowe
    UINT32 FirmwareRevision;
    EFI_HANDLE ConsoleInHandle;
    EFI_SIMPLE_TEXT_INPUT_PROTOCOL* ConIn;              // Klawiatura
    EFI_HANDLE ConsoleOutHandle;
    EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL* ConOut;            // Ekran tekstowy
    EFI_HANDLE StandardErrorHandle;
    EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL* StdErr;
    void* RuntimeServices;
    EFI_BOOT_SERVICES* BootServices;
    UINTN NumberOfTableEntries;
    EFI_CONFIGURATION_TABLE* ConfigurationTable;        // Tu leży m.in. wskaźnik na tablice ACPI
} EFI_SYSTEM_TABLE;

// ---------------------------------------------------------------------
// GRAFIKA (Graphics Output Protocol, w skrócie GOP)
// ---------------------------------------------------------------------
#define PixelRedGreenBlueReserved8BitPerColor 0     // Bajty w pamięci: czerwony, zielony, niebieski, wolny
#define PixelBlueGreenRedReserved8BitPerColor 1     // Bajty w pamięci: niebieski, zielony, czerwony, wolny
#define PixelBitMask                          2     // Układ opisują maski bitowe
#define PixelBltOnly                          3     // Nie ma bufora ramki - rysować można tylko funkcją Blt

typedef struct {
    UINT32 Version;
    UINT32 HorizontalResolution;
    UINT32 VerticalResolution;
    UINT32 PixelFormat;
    UINT32 RedMask, GreenMask, BlueMask, ReservedMask;
    UINT32 PixelsPerScanLine;       // Linia w pamięci może być dłuższa niż na ekranie
} EFI_GRAPHICS_OUTPUT_MODE_INFORMATION;

typedef struct {
    UINT32 MaxMode;                 // Liczba dostępnych trybów
    UINT32 Mode;                    // Numer trybu ustawionego teraz
    EFI_GRAPHICS_OUTPUT_MODE_INFORMATION* Info;
    UINTN SizeOfInfo;
    UINT64 FrameBufferBase;         // Adres fizyczny bufora ramki
    UINTN FrameBufferSize;
} EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE;

struct EFI_GRAPHICS_OUTPUT_PROTOCOL;
typedef struct EFI_GRAPHICS_OUTPUT_PROTOCOL {
    EFI_STATUS (EFIAPI *QueryMode)(struct EFI_GRAPHICS_OUTPUT_PROTOCOL* This, UINT32 ModeNumber,
                                   UINTN* SizeOfInfo, EFI_GRAPHICS_OUTPUT_MODE_INFORMATION** Info);
    EFI_STATUS (EFIAPI *SetMode)(struct EFI_GRAPHICS_OUTPUT_PROTOCOL* This, UINT32 ModeNumber);
    void* Blt;
    EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE* Mode;
} EFI_GRAPHICS_OUTPUT_PROTOCOL;

// ---------------------------------------------------------------------
// PLIKI (Loaded Image, Simple File System, File Protocol)
// ---------------------------------------------------------------------
typedef struct {
    UINT32 Revision;
    EFI_HANDLE ParentHandle;
    EFI_SYSTEM_TABLE* SystemTable;
    EFI_HANDLE DeviceHandle;        // Urządzenie (partycja), z którego wczytano nasz program
    void* FilePath;
    void* Reserved;
    UINT32 LoadOptionsSize;
    void* LoadOptions;
    void* ImageBase;                // Gdzie w pamięci leży nasz program
    UINT64 ImageSize;
} EFI_LOADED_IMAGE_PROTOCOL;

struct EFI_FILE_PROTOCOL;
typedef struct EFI_FILE_PROTOCOL {
    UINT64 Revision;
    EFI_STATUS (EFIAPI *Open)(struct EFI_FILE_PROTOCOL* This, struct EFI_FILE_PROTOCOL** NewHandle,
                              CHAR16* FileName, UINT64 OpenMode, UINT64 Attributes);
    EFI_STATUS (EFIAPI *Close)(struct EFI_FILE_PROTOCOL* This);
    void* Delete;
    EFI_STATUS (EFIAPI *Read)(struct EFI_FILE_PROTOCOL* This, UINTN* BufferSize, void* Buffer);
    void* Write;
    void* GetPosition;
    void* SetPosition;
    EFI_STATUS (EFIAPI *GetInfo)(struct EFI_FILE_PROTOCOL* This, EFI_GUID* InformationType,
                                 UINTN* BufferSize, void* Buffer);
    void* SetInfo;
    void* Flush;
} EFI_FILE_PROTOCOL;

#define EFI_FILE_MODE_READ 1

typedef struct EFI_SIMPLE_FILE_SYSTEM_PROTOCOL {
    UINT64 Revision;
    EFI_STATUS (EFIAPI *OpenVolume)(struct EFI_SIMPLE_FILE_SYSTEM_PROTOCOL* This, EFI_FILE_PROTOCOL** Root);
} EFI_SIMPLE_FILE_SYSTEM_PROTOCOL;

typedef struct {
    UINT16 Year; UINT8 Month, Day, Hour, Minute, Second, Pad1;
    UINT32 Nanosecond; short TimeZone; UINT8 Daylight, Pad2;
} EFI_TIME;

typedef struct {
    UINT64 Size;                    // Rozmiar tej struktury razem z nazwą
    UINT64 FileSize;                // Rozmiar pliku w bajtach
    UINT64 PhysicalSize;
    EFI_TIME CreateTime, LastAccessTime, ModificationTime;
    UINT64 Attribute;
    CHAR16 FileName[1];             // Nazwa zmiennej długości
} EFI_FILE_INFO;

// Kontrola: jeśli któraś struktura ma inny rozmiar, niż wynika ze specyfikacji, pomyliliśmy pola
_Static_assert(sizeof(EFI_TABLE_HEADER) == 24, "naglowek tabeli UEFI ma 24 bajty");
_Static_assert(sizeof(EFI_MEMORY_DESCRIPTOR) == 40, "opis obszaru pamieci ma 40 bajtow");
_Static_assert(sizeof(EFI_SYSTEM_TABLE) == 120, "tabela systemowa ma 120 bajtow");
_Static_assert(sizeof(EFI_BOOT_SERVICES) == 24 + 44 * 8, "tabela uslug rozruchowych: 44 wskazniki");
_Static_assert(sizeof(EFI_TIME) == 16, "czas UEFI ma 16 bajtow");

#endif
