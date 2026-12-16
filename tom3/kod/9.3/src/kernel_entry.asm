; --- PLIK: src/kernel_entry.asm ---
; Brama wejściowa jądra. Od tego rozdziału nie mamy własnego bootloadera:
; jądro wczytuje GRUB, a ten plik mówi mu, jak to zrobić (nagłówek Multiboot).

[BITS 32]

; ---------------------------------------------------------------------
; NAGŁÓWEK MULTIBOOT
; GRUB przeszukuje pierwsze 8 KB pliku jądra w poszukiwaniu tych liczb.
; ---------------------------------------------------------------------
; Tryb, o który prosimy. Wartości można podać przy budowaniu: make GFX_W=800 GFX_H=600 GFX_BPP=16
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
MB_CHECKSUM  equ -(MB_MAGIC + MB_FLAGS)   ; Suma trzech pól musi dać zero

section .multiboot
align 4
    dd MB_MAGIC
    dd MB_FLAGS
    dd MB_CHECKSUM
    dd 0, 0, 0, 0, 0                ; Pola adresowe - nieużywane, bo jądro jest plikiem ELF
    dd 0                            ; Rodzaj trybu: 0 = graficzny z liniowym buforem ramki
    dd GFX_W                        ; Szerokość   } to tylko PROŚBA: dostaniemy tryb najbliższy temu,
    dd GFX_H                        ; Wysokość    } co karta potrafi. Dlatego jądro niczego nie zakłada,
    dd GFX_BPP                      ; Bitów na piksel } tylko czyta, co naprawdę ustawiono.

; ---------------------------------------------------------------------
; STOS JĄDRA: 16 KB w obszarze zmiennych niezainicjalizowanych
; ---------------------------------------------------------------------
section .bss
align 16
global stack_bottom
global stack_top
stack_bottom:
    resb 16384
stack_top:

; ---------------------------------------------------------------------
; NASZA TABLICA GDT (ta sama co w tomie 1: wpis pusty, kod, dane)
; GRUB ma własną GDT, ale nie wolno nam na niej polegać.
; ---------------------------------------------------------------------
section .data
align 8
gdt_start:
    dq 0                            ; Wpis pusty
    dw 0xFFFF, 0x0000               ; Segment kodu:  limit, baza
    db 0x00, 10011010b, 11001111b, 0x00
    dw 0xFFFF, 0x0000               ; Segment danych: limit, baza
    db 0x00, 10010010b, 11001111b, 0x00
gdt_end:
gdt_descriptor:
    dw gdt_end - gdt_start - 1
    dd gdt_start

; ---------------------------------------------------------------------
; TYMCZASOWE TABLICE STRON
; Jedna tablica stron (opisuje pierwsze 4 MB pamięci) i katalog stron.
; Leżą w .bss, więc GRUB wyzerował je za nas.
; ---------------------------------------------------------------------
KERNEL_BASE equ 0xC0000000          ; Ta sama liczba co w linker.ld i include/vmm.h

section .bss
align 4096
boot_page_directory:
    resb 4096
boot_page_table:
    resb 4096

; ---------------------------------------------------------------------
; PUNKT WEJŚCIA (część niska)
; GRUB oddaje sterowanie w Trybie Chronionym, z wyłączonymi przerwaniami
; i BEZ stronicowania:
;   EAX = 0x2BADB002 (dowód, że wczytał nas program zgodny z Multiboot)
;   EBX = adres (fizyczny!) struktury z informacjami o komputerze
;
; Ten fragment jest zlinkowany pod adresem fizycznym (sekcja .boot). Wszystkie
; pozostałe symbole jądra mają adresy o 3 GB za wysokie - dopóki stronicowanie
; nie działa, musimy od każdego ręcznie odejmować KERNEL_BASE.
; ---------------------------------------------------------------------
section .boot progbits alloc exec nowrite align=16     ; "exec": w tej sekcji jest kod
global _start
_start:
    ; 1. Wypełniamy tablicę stron: wpis nr N wskazuje ramkę nr N (adres N * 4096).
    ;    Dolne bity "3" to flagi: strona obecna (1) + wolno pisać (2).
    mov edi, boot_page_table - KERNEL_BASE
    mov esi, 0                      ; Adres fizyczny kolejnej ramki
    mov ecx, 1024                   ; 1024 wpisy = 4 MB
.fill:
    mov edx, esi
    or edx, 3
    mov [edi], edx
    add edi, 4
    add esi, 4096
    loop .fill

    ; 2. Tę JEDNĄ tablicę wpisujemy do katalogu w DWÓCH miejscach:
    ;    wpis 0   - adresy 0x00000000-0x003FFFFF (żeby ten kod mógł działać dalej),
    ;    wpis 768 - adresy 0xC0000000-0xC03FFFFF (docelowy dom jądra; 768 = 0xC0000000 / 4 MB).
    mov dword [boot_page_directory - KERNEL_BASE + 0 * 4],   boot_page_table - KERNEL_BASE + 3
    mov dword [boot_page_directory - KERNEL_BASE + 768 * 4], boot_page_table - KERNEL_BASE + 3

    ; 3. Włączamy stronicowanie: CR3 = adres katalogu, bit 31 rejestru CR0 = 1
    mov ecx, boot_page_directory - KERNEL_BASE
    mov cr3, ecx
    mov ecx, cr0
    or ecx, 0x80000000
    mov cr0, ecx

    ; 4. Skok na Wzgórze. Zwykły "jmp higher_half" też by zadziałał (Linker zna oba adresy),
    ;    ale skok przez rejestr mówi wprost, pod jaki adres idziemy.
    mov ecx, higher_half
    jmp ecx

; ---------------------------------------------------------------------
; PUNKT WEJŚCIA (część wysoka) - tu procesor wykonuje już kod spod 0xC01xxxxx
; ---------------------------------------------------------------------
section .text
[EXTERN main]
higher_half:
    mov esp, stack_top              ; Stosu nie dostajemy - ustawiamy własny

    lgdt [gdt_descriptor]           ; Wczytujemy naszą GDT...
    jmp 0x08:.reload_cs             ; ...i przeładowujemy CS dalekim skokiem
.reload_cs:
    mov cx, 0x10                    ; (używamy CX, żeby nie zniszczyć EAX)
    mov ds, cx
    mov es, cx
    mov fs, cx
    mov gs, cx
    mov ss, cx

    add ebx, KERNEL_BASE            ; Adres informacji Multiboot zamieniamy na wirtualny
    push ebx                        ; Drugi argument main(): adres informacji Multiboot
    push eax                        ; Pierwszy argument main(): liczba magiczna
    call main                       ; Brygadzista wzywa Architekta!

.hang:
    cli
    hlt
    jmp .hang
