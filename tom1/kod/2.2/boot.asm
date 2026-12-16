; --- PLIK: boot.asm ---
[BITS 16]
[ORG 0x7C00]

start:
    ; --- Higiena trybu rzeczywistego (segmenty + stos) ---
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, 0x7C00

    ; --- Czyścimy ekran (tryb tekstowy 80x25), żeby zniknęły napisy BIOS-u ---
    mov ax, 0x0003          ; AH=0x00 (ustaw tryb wideo), AL=0x03 (tekst 80x25)
    int 0x10                ; DL nie jest ruszany - nadal trzyma numer napędu

    ; --- WCZYTANIE JĄDRA z dysku do RAM pod adres 0x10000 ---
    ; BIOS wczytuje tylko sektor 1 (bootloader). Kernel doklejony przez `cat`
    ; leży od sektora 2 i musimy go skopiować do pamięci sami, przerwaniem
    ; BIOS-u int 0x13. Cel podajemy jako parę ES:BX = 0x1000:0x0000,
    ; czyli adres fizyczny 0x1000 * 16 + 0 = 0x10000 (64 KB).
    mov ax, 0x1000
    mov es, ax              ; ES = 0x1000
    xor bx, bx              ; BX = 0  -> ES:BX = 0x1000:0x0000 = 0x10000
    mov ah, 0x02            ; funkcja: czytaj sektory
    mov al, 64              ; 64 sektory = 32 KB (patrz UWAGA o rozmiarze jądra)
    mov ch, 0               ; cylinder początkowy 0
    mov dh, 0               ; głowica początkowa 0
    mov cl, 2               ; sektor startowy 2 (1 to bootloader)
    int 0x13                ; DL zostawiamy - BIOS trzyma tam numer napędu
    jc  disk_error

    ; --- Linia A20 (dostęp do RAM powyżej 1 MB) ---
    in al, 0x92
    or al, 2
    out 0x92, al

    ; --- EWOLUCJA DO 32-BITÓW (Tryb Chroniony) ---
    cli
    lgdt [gdt_descriptor]
    mov eax, cr0
    or  eax, 0x1
    mov cr0, eax
    jmp 0x08:init_pm

disk_error:
    mov ah, 0x0E            ; odczyt się nie udał: wypisz 'E' i stań
    mov al, 'E'
    int 0x10
.halt:
    hlt
    jmp .halt

[BITS 32]
init_pm:
    ; KRYTYCZNE: przeładuj segmenty selektorem DANYCH (0x10) i ustaw stos 32-bit.
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax
    mov esp, 0x90000

    call 0x10000            ; skok do jądra w języku C
    jmp $

; ====================================================================
; GLOBAL DESCRIPTOR TABLE (GDT)
; ====================================================================
gdt_start:
gdt_null:
    dd 0x0
    dd 0x0
gdt_code:
    dw 0xffff
    dw 0x0
    db 0x0
    db 10011010b
    db 11001111b
    db 0x0
gdt_data:
    dw 0xffff
    dw 0x0
    db 0x0
    db 10010010b
    db 11001111b
    db 0x0
gdt_end:

gdt_descriptor:
    dw gdt_end - gdt_start - 1
    dd gdt_start

times 510-($-$$) db 0
dw 0xAA55
