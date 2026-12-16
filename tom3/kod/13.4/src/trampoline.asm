; --- PLIK: src/trampoline.asm ---
; Trampolina: pierwsze rozkazy, jakie wykonuje każdy DODATKOWY procesor.
;
; Procesor budzony sygnałem SIPI startuje w trybie rzeczywistym, 16-bitowym. Do jądra
; 64-bitowego ma więc dalej niż dotąd - o jeden tryb:
;   tryb rzeczywisty -> tryb chroniony (32 bity) -> tryb długi (64 bity) -> skok "na wzgórze".
; Środkowy odcinek to te same kroki, które pierwszy procesor wykonał w kernel_entry.asm:
; PAE, tablice stron, bit LME, stronicowanie, daleki skok do segmentu 64-bitowego.
; Tablic stron nie budujemy - bierzemy gotowe tablice jądra.
;
; Ten kod jest częścią jądra, ale przed użyciem zostaje SKOPIOWANY pod adres fizyczny 0x8000.
; Każdy adres liczymy więc jako 0x8000 + odległość od początku trampoliny.

TRAMPOLINE_ADDRESS equ 0x8000
%define AT(label) (TRAMPOLINE_ADDRESS + (label) - ap_trampoline_start)

global ap_trampoline_start
global ap_trampoline_end
global ap_param_cr3
global ap_param_cr4
global ap_param_cr0
global ap_param_efer
global ap_param_stack
global ap_param_entry

section .text
[BITS 16]
ap_trampoline_start:
    cli
    xor ax, ax
    mov ds, ax
    lgdt [AT(ap_gdt_pointer)]
    mov eax, cr0
    or eax, 1                       ; Bit PE: tryb chroniony
    mov cr0, eax
    jmp dword 0x08:AT(ap_protected) ; Daleki skok ładuje CS i kończy przejście

[BITS 32]
ap_protected:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov ss, ax

    mov eax, [AT(ap_param_cr4)]     ; Te same ustawienia CR4 co pierwszy procesor (w tym PAE)
    mov cr4, eax
    mov eax, [AT(ap_param_cr3)]     ; Te same tablice stron, z których korzysta jądro
    mov cr3, eax
    mov ecx, 0xC0000080             ; Rejestr EFER: przepisujemy ustawienia pierwszego procesora (bit LME)
    mov eax, [AT(ap_param_efer)]
    xor edx, edx
    wrmsr
    mov eax, [AT(ap_param_cr0)]     ; Włączamy stronicowanie - procesor wchodzi w tryb długi
    mov cr0, eax
    jmp 0x18:AT(ap_long)            ; Segment kodu z bitem L: od teraz rozkazy 64-bitowe

[BITS 64]
ap_long:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov fs, ax
    mov gs, ax
    mov rsp, [AT(ap_param_stack)]   ; Własny stos - każdy procesor musi mieć osobny
    xor rbp, rbp
    push qword 0                    ; Udawany adres powrotu: funkcja w C zakłada, że ktoś ją WYWOŁAŁ
    mov rax, [AT(ap_param_entry)]
    jmp rax                         ; Skok "na wzgórze", do funkcji w C. Stąd już nie wracamy.

align 8
ap_gdt:
    dq 0                            ; Wpis zerowy
    dq 0x00CF9A000000FFFF           ; 0x08: kod 32-bitowy (na odcinek trybu chronionego)
    dq 0x00CF92000000FFFF           ; 0x10: dane
    dq 0x00209A0000000000           ; 0x18: kod 64-bitowy (bit L)
ap_gdt_pointer:
    dw 31                           ; Rozmiar tablicy minus 1
    dd AT(ap_gdt)

; Parametry, które pierwszy procesor wpisuje przed obudzeniem kolejnego
align 8
ap_param_cr3:   dq 0
ap_param_cr4:   dq 0
ap_param_cr0:   dq 0
ap_param_efer:  dq 0
ap_param_stack: dq 0
ap_param_entry: dq 0
ap_trampoline_end:
