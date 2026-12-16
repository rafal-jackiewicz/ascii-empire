; --- PLIK: src/trampoline.asm ---
; Trampolina: pierwsze rozkazy, jakie wykonuje każdy DODATKOWY procesor.
;
; Procesor budzony sygnałem SIPI startuje jak komputer z 1981 roku: w trybie rzeczywistym,
; 16-bitowym, bez stronicowania, pod adresem z pierwszego megabajta. Musi więc sam przejść
; drogę, którą nasz pierwszy procesor przeszedł w tomie 1 i w rozdziale 5.2 tomu 2:
;   tryb rzeczywisty -> tryb chroniony -> stronicowanie -> skok "na wzgórze" do kodu w C.
;
; Ten kod jest częścią jądra, ale przed użyciem zostaje SKOPIOWANY pod adres fizyczny 0x8000.
; Dlatego nie wolno w nim używać zwykłych etykiet (one znają adresy "ze wzgórza"):
; każdy adres liczymy jako 0x8000 + odległość od początku trampoliny.

TRAMPOLINE_ADDRESS equ 0x8000
%define AT(label) (TRAMPOLINE_ADDRESS + (label) - ap_trampoline_start)

global ap_trampoline_start
global ap_trampoline_end
global ap_param_cr3
global ap_param_cr0
global ap_param_stack
global ap_param_entry

section .text
[BITS 16]
ap_trampoline_start:
    cli
    xor ax, ax
    mov ds, ax
    lgdt [AT(ap_gdt_pointer)]       ; Tymczasowa tablica GDT: te same dwa segmenty co w jądrze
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
    mov fs, ax
    mov gs, ax

    mov eax, [AT(ap_param_cr3)]     ; Ten sam katalog stron, z którego korzysta jądro
    mov cr3, eax
    mov eax, [AT(ap_param_cr0)]     ; Te same ustawienia co pierwszy procesor (w tym stronicowanie)
    mov cr0, eax

    mov esp, [AT(ap_param_stack)]   ; Własny stos - każdy procesor musi mieć osobny
    mov eax, [AT(ap_param_entry)]
    jmp eax                         ; Skok "na wzgórze", do funkcji w C. Stąd już nie wracamy.

align 8
ap_gdt:
    dq 0                            ; Wpis zerowy
    dq 0x00CF9A000000FFFF           ; 0x08: kod, cała pamięć, pierścień 0
    dq 0x00CF92000000FFFF           ; 0x10: dane
ap_gdt_pointer:
    dw 23                           ; Rozmiar tablicy minus 1
    dd AT(ap_gdt)

; Parametry, które pierwszy procesor wpisuje przed obudzeniem kolejnego
ap_param_cr3:   dd 0
ap_param_cr0:   dd 0
ap_param_stack: dd 0
ap_param_entry: dd 0
ap_trampoline_end:
