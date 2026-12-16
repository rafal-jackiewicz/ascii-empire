; --- PLIK: src/kernel_entry.asm ---
; Dwie bramy do jądra.
;
; BRAMA PIERWSZA (_start): Wielki Skok z trybu 32-bitowego, w którym zostawia nas GRUB,
; do trybu 64-bitowego ("długiego").
;
; Droga ma pięć kroków i każdy z nich jest obowiązkowy:
;   1. sprawdzić, czy procesor w ogóle umie tryb długi (CPUID),
;   2. zbudować CZTEROPOZIOMOWE tablice stron - tryb długi nie istnieje bez stronicowania,
;   3. włączyć rozszerzenie adresów fizycznych (bit PAE w rejestrze CR4),
;   4. ustawić bit LME ("Long Mode Enable") w rejestrze EFER i włączyć stronicowanie (CR0),
;   5. dalekim skokiem załadować 64-bitowy segment kodu.
; Po kroku 4 procesor jest w trybie długim, ale wykonuje jeszcze kod 32-bitowy ("tryb zgodności").
; Dopiero daleki skok do segmentu z bitem L przestawia go na rozkazy 64-bitowe.
;
; BRAMA DRUGA (uefi_entry, od rozdziału 11.2): wejście dla naszego programu ładującego UEFI.
; Procesor JEST już w trybie długim, bo w nim pracuje firmware - z pięciu kroków zostaje jeden:
; własne tablice stron (krok 2), bo tablice firmware nie znają adresów "ze wzgórza".
; Za obiema bramami droga jest wspólna (etykieta long_mode_common).

%ifndef GFX_W
%define GFX_W 1024
%endif
%ifndef GFX_H
%define GFX_H 768
%endif
%ifndef GFX_BPP
%define GFX_BPP 32
%endif

MB_MAGIC     equ 0x1BADB002         ; Sygnatura: "1 BAD BOOT"
MB_ALIGN     equ 1 << 0             ; Wyrównaj wczytywane moduły do granic stron
MB_MEMINFO   equ 1 << 1             ; Podaj nam mapę pamięci
MB_VIDEO     equ 1 << 2             ; Ustaw za nas tryb graficzny
MB_FLAGS     equ MB_ALIGN | MB_MEMINFO | MB_VIDEO
MB_CHECKSUM  equ -(MB_MAGIC + MB_FLAGS)

KERNEL_BASE  equ 0xFFFF800000000000 ; Ta sama liczba co w linker.ld i include/vmm.h

section .multiboot
align 4
    dd MB_MAGIC
    dd MB_FLAGS
    dd MB_CHECKSUM
    dd 0, 0, 0, 0, 0                ; Pola adresowe - nieużywane, bo jądro jest plikiem ELF
    dd 0                            ; Rodzaj trybu: 0 = graficzny z liniowym buforem ramki
    dd GFX_W
    dd GFX_H
    dd GFX_BPP

; NASZ WŁASNY NAGŁÓWEK - ten sam pomysł co nagłówek Multiboot powyżej. Program ładujący UEFI
; szuka na początku jądra napisu "AEBOOT64"; tuż za nim leży adres drugiej bramy.
align 8
    db "AEBOOT64"
    dq uefi_entry

; BUDOWA TABLIC STRON NA START (krok 2). Potrzebują jej obie bramy, a jedna jest 32-bitowa
; i druga 64-bitowa - wspólnej funkcji mieć nie mogą. Makro wstawia więc te same rozkazy
; w oba miejsca; zapisane są tak, żeby znaczyły to samo w obu trybach (operacje na rejestrach
; 32-bitowych i adresy poniżej 4 GB). Niszczy rejestry EAX, ECX i EDI.
;
; Cztery poziomy: PML4 -> PDPT -> PD -> PT, każda tablica to 512 wpisów po 8 bajtów.
; Na start wystarczą nam trzy tablice: wpis w PD może wskazać od razu "dużą stronę" 2 MB
; (bit 7), więc jedna tablica PD pokrywa cały pierwszy gigabajt pamięci.
; Ten gigabajt ma być widoczny pod DWOMA adresami wirtualnymi:
;   - 0x0000000000000000 (wpis PML4 nr 0)   - bo spod takich adresów właśnie wykonujemy kod,
;   - 0xFFFF800000000000 (wpis PML4 nr 256) - bo pod takie adresy zlinkowane jest jądro.
%macro BUILD_BOOT_TABLES 0
    cld
    mov edi, boot_pml4              ; Najpierw zerujemy wszystkie trzy tablice (3 x 1024 słowa po 4 bajty)
    xor eax, eax
    mov ecx, 3 * 1024
    rep stosd

    mov eax, boot_pdpt
    or eax, 3                       ; Obecna + zapisywalna
    mov [boot_pml4 + 0 * 8], eax
    mov [boot_pml4 + 256 * 8], eax
    mov eax, boot_pd
    or eax, 3
    mov [boot_pdpt + 0 * 8], eax

    xor ecx, ecx                    ; Numer wpisu w PD
%%fill_pd:
    mov eax, ecx
    shl eax, 21                     ; Adres fizyczny: numer * 2 MB
    or eax, 0x83                    ; Obecna + zapisywalna + DUŻA strona (bit 7)
    mov [boot_pd + ecx * 8], eax
    inc ecx
    cmp ecx, 512
    jne %%fill_pd
%endmacro

; =====================================================================
; CZĘŚĆ 32-BITOWA. Działa pod adresami FIZYCZNYMI, bez stronicowania.
; =====================================================================
section .boot progbits alloc exec nowrite align=16
[BITS 32]
global _start
_start:
    cli
    mov esp, boot_stack_top         ; Mały stos tylko na czas skoku
    push ebx                        ; Adres (fizyczny) informacji Multiboot - chowamy na stosie,
    push eax                        ; ...liczbę magiczną też: CPUID i budowa tablic zniszczą rejestry

    ; --- Krok 1: czy procesor umie tryb długi? ---
    mov eax, 0x80000000             ; "Do którego numeru wolno zadawać pytania rozszerzone?"
    cpuid
    cmp eax, 0x80000001
    jb .no_long_mode
    mov eax, 0x80000001
    cpuid
    test edx, 1 << 29               ; Bit 29 rejestru EDX: Long Mode
    jz .no_long_mode

    ; --- Krok 2: tablice stron ---
    BUILD_BOOT_TABLES

    ; --- Krok 3: rozszerzenie adresów fizycznych (PAE) ---
    mov eax, cr4
    or eax, 1 << 5
    mov cr4, eax

    mov eax, boot_pml4              ; Rejestr CR3: adres FIZYCZNY tablicy najwyższego poziomu
    mov cr3, eax

    ; --- Krok 4: bit LME w rejestrze EFER, potem stronicowanie ---
    ; EFER to "rejestr modelowy" (MSR) numer 0xC0000080. Takie rejestry czyta się i zapisuje
    ; rozkazami rdmsr/wrmsr: numer w ECX, wartość w parze EDX:EAX.
    mov ecx, 0xC0000080
    rdmsr
    or eax, 1 << 8                  ; LME: Long Mode Enable
    wrmsr

    mov eax, cr0
    or eax, 1 << 31                 ; PG: stronicowanie. W tej chwili procesor wchodzi w tryb długi.
    mov cr0, eax

    pop edi                         ; Liczba magiczna Multiboot: pierwszy argument funkcji main
    pop esi                         ; Adres informacji Multiboot: drugi argument

    ; --- Krok 5: 64-bitowy segment kodu ---
    lgdt [boot_gdt_pointer]
    jmp 0x08:long_mode_common       ; Daleki skok: CS = segment z bitem L, od teraz rozkazy 64-bitowe

.no_long_mode:
    ; Nie mamy jeszcze ani ekranu, ani kprintf. Wypisujemy komunikat wprost na port szeregowy
    ; (COM1, port 0x3F8) i zatrzymujemy procesor.
    mov esi, no_long_mode_text
.next_char:
    lodsb
    test al, al
    jz .halt
    mov dx, 0x3F8
    out dx, al
    jmp .next_char
.halt:
    cli
    hlt
    jmp .halt

no_long_mode_text: db "Ten procesor nie ma trybu 64-bitowego - jadro nie wystartuje.", 13, 10, 0

; Tymczasowa tablica GDT. W trybie długim baza i limit segmentów są ignorowane;
; z całego wpisu liczą się bity praw oraz bit L (bit 53): "to jest kod 64-bitowy".
align 8
boot_gdt:
    dq 0                            ; Wpis pusty
    dq 0x00209A0000000000           ; 0x08: kod jądra, bit L
    dq 0x0000920000000000           ; 0x10: dane jądra
boot_gdt_pointer:
    dw $ - boot_gdt - 1
    dd boot_gdt
    dd 0                            ; W trybie 64-bitowym adres tablicy ma 8 bajtów - dopisujemy górną połowę

; =====================================================================
; CZĘŚĆ 64-BITOWA (jeszcze pod niskimi adresami)
; =====================================================================
[BITS 64]
[EXTERN main]

; BRAMA DRUGA: tu skacze nasz program ładujący UEFI (uefi/loader.c), już po ExitBootServices.
; Umowa: RDI = adres fizyczny Listu Polecającego (struktura BootInfo, poniżej 1 GB).
; Zastajemy tryb 64-bitowy, przerwania nieznanego pochodzenia i tablice stron firmware,
; w których adres wirtualny = adres fizyczny. Stos też jest jeszcze cudzy.
global uefi_entry
uefi_entry:
    cli
    mov rsp, boot_stack_top         ; Własny stos (firmware zostawiło nam swój, w pamięci, którą zaraz rozdamy)
    mov rbx, rdi                    ; List Polecający chowamy w rejestrze, którego makro nie rusza

    BUILD_BOOT_TABLES
    mov rax, boot_pml4
    mov cr3, rax                    ; Nasze tablice stron. Kod spod niskich adresów działa dalej (wpis PML4 nr 0).

    ; Własna GDT i własny segment kodu. Daleki skok pod stały adres w trybie 64-bitowym nie istnieje,
    ; więc - jak w gdt.c - odkładamy na stos selektor i adres, a zdejmuje je "daleki powrót".
    lgdt [boot_gdt_pointer]
    push qword 0x08
    mov rax, .own_segment
    push rax
    o64 retf
.own_segment:
    mov edi, 0xAE64B007             ; BOOT_ENTRY_MAGIC: "wczytał mnie program ładujący ASCII Empire"
    mov rsi, rbx                    ; Adres Listu Polecającego: drugi argument funkcji main

; WSPÓLNA DROGA obu bram. Umowa: EDI = liczba magiczna, ESI/RSI = adres FIZYCZNY danych startowych.
long_mode_common:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov fs, ax
    mov gs, ax

    mov rsp, stack_top              ; Prawdziwy stos jądra - już pod adresem "ze wzgórza"
    xor rbp, rbp                    ; RBP = 0: tu kończy się ślad stosu

    ; Umowa wywołań x86-64: pierwszy argument w RDI, drugi w RSI.
    ; Zapis do rejestru 32-bitowego zeruje górną połowę 64-bitowego.
    mov edi, edi
    mov esi, esi
    mov rax, KERNEL_BASE
    add rsi, rax                    ; Adres danych startowych zamieniamy na wirtualny

    mov rax, main                   ; Adres 64-bitowy, daleko poza zasięgiem zwykłego "call"
    call rax                        ; Brygadzista wzywa Architekta
.hang:
    cli
    hlt
    jmp .hang

; Pamięć używana tylko przez kod startowy: trzy tablice stron i mały stos.
; Leży pod niskimi adresami i nie zajmuje miejsca w pliku (nobits).
section .boot.bss nobits alloc noexec write align=4096
boot_pml4: resb 4096
boot_pdpt: resb 4096
boot_pd:   resb 4096
boot_stack: resb 4096
boot_stack_top:

; Stos jądra (wątku głównego) - zwykła sekcja .bss, czyli adresy "ze wzgórza"
section .bss
align 16
global stack_bottom
global stack_top
stack_bottom:
    resb 16384
stack_top:
