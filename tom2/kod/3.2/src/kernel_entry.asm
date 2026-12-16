; --- PLIK: src/kernel_entry.asm ---
; Brama wejściowa jądra. Od tego rozdziału nie mamy własnego bootloadera:
; jądro wczytuje GRUB, a ten plik mówi mu, jak to zrobić (nagłówek Multiboot).

[BITS 32]

; ---------------------------------------------------------------------
; NAGŁÓWEK MULTIBOOT
; GRUB przeszukuje pierwsze 8 KB pliku jądra w poszukiwaniu tych liczb.
; ---------------------------------------------------------------------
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
    dd 1024                         ; Szerokość
    dd 768                          ; Wysokość
    dd 24                           ; Bitów na piksel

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
; PUNKT WEJŚCIA
; GRUB oddaje sterowanie w Trybie Chronionym, z wyłączonymi przerwaniami:
;   EAX = 0x2BADB002 (dowód, że wczytał nas program zgodny z Multiboot)
;   EBX = adres struktury z informacjami o komputerze
; Zmienne globalne (.bss) GRUB wyzerował już za nas.
; ---------------------------------------------------------------------
section .text
[EXTERN main]
global _start
_start:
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

    push ebx                        ; Drugi argument main(): adres informacji Multiboot
    push eax                        ; Pierwszy argument main(): liczba magiczna
    call main                       ; Brygadzista wzywa Architekta!

.hang:
    cli
    hlt
    jmp .hang
