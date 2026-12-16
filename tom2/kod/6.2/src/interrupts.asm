; --- PLIK: src/interrupts.asm ---
[BITS 32]

; Funkcje obsługi napisane w C (pliki timer.c, keyboard.c, mouse.c, idt.c)
[EXTERN timer_handler_c]
[EXTERN keyboard_handler_c]
[EXTERN mouse_handler_c]
[EXTERN isr50_handler_c]

; Wystawiamy adresy "łapaczy" dla tablicy IDT
global isr32
global isr33
global isr44
global isr50

; IRQ0 - Zegar PIT (Przerwanie 32)
isr32:
    pusha                   ; Zamrażamy stan gry (zapisujemy rejestry)
    call timer_handler_c    ; Stawiamy kreskę na tablicy w C
    popa                    ; Odtwarzamy stan gry
    iretd                   ; Wracamy do głównej pętli!

; IRQ1 - Klawiatura (Przerwanie 33)
isr33:
    pusha
    call keyboard_handler_c ; Zgłaszamy zdarzenie do Kolejki
    popa
    iretd

; IRQ12 - Mysz PS/2 (Przerwanie 44)
isr44:
    pusha
    call mouse_handler_c    ; Zbieramy fragment telegramu
    popa
    iretd

; Dzwonek Testowy (Przerwanie 50)
isr50:
    pusha
    call isr50_handler_c
    popa
    iretd

; =====================================================================
; WYJĄTKI PROCESORA (numery 0-31)
; =====================================================================
[EXTERN exception_handler_c]

; Przy niektórych wyjątkach procesor sam odkłada na stos "kod błędu", przy innych nie.
; Żeby funkcja w C zawsze widziała taki sam układ stosu, tam gdzie kodu nie ma,
; dokładamy sztuczne zero. Potem odkładamy numer wyjątku i skaczemy do części wspólnej.
%macro EXC_BEZ_KODU 1
exc%1:
    push dword 0            ; Sztuczny kod błędu
    push dword %1           ; Numer wyjątku
    jmp exc_common
%endmacro

%macro EXC_Z_KODEM 1
exc%1:
    push dword %1           ; Numer wyjątku (kod błędu odłożył już procesor)
    jmp exc_common
%endmacro

EXC_BEZ_KODU 0
EXC_BEZ_KODU 1
EXC_BEZ_KODU 2
EXC_BEZ_KODU 3
EXC_BEZ_KODU 4
EXC_BEZ_KODU 5
EXC_BEZ_KODU 6
EXC_BEZ_KODU 7
EXC_Z_KODEM  8
EXC_BEZ_KODU 9
EXC_Z_KODEM  10
EXC_Z_KODEM  11
EXC_Z_KODEM  12
EXC_Z_KODEM  13
EXC_Z_KODEM  14
EXC_BEZ_KODU 15
EXC_BEZ_KODU 16
EXC_Z_KODEM  17
EXC_BEZ_KODU 18
EXC_BEZ_KODU 19
EXC_BEZ_KODU 20
EXC_Z_KODEM  21
EXC_BEZ_KODU 22
EXC_BEZ_KODU 23
EXC_BEZ_KODU 24
EXC_BEZ_KODU 25
EXC_BEZ_KODU 26
EXC_BEZ_KODU 27
EXC_BEZ_KODU 28
EXC_Z_KODEM  29
EXC_Z_KODEM  30
EXC_BEZ_KODU 31

exc_common:
    pusha                       ; Osiem rejestrów ogólnego przeznaczenia
    push esp                    ; Argument dla C: adres, pod którym leży cały zapisany stan
    call exception_handler_c
    add esp, 4                  ; Zdejmujemy argument
    popa
    add esp, 8                  ; Zdejmujemy numer wyjątku i kod błędu
    iretd

; Tablica adresów wszystkich 32 "łapaczy" - kod w C wpisze je do IDT w pętli
section .data
global exception_stubs
exception_stubs:
%assign i 0
%rep 32
    dd exc %+ i
%assign i i+1
%endrep
