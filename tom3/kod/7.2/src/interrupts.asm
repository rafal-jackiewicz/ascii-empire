; --- PLIK: src/interrupts.asm ---
[BITS 32]

; Funkcje obsługi napisane w C (pliki timer.c, keyboard.c, mouse.c, idt.c, ahci.c)
[EXTERN timer_handler_c]
[EXTERN keyboard_handler_c]
[EXTERN mouse_handler_c]
[EXTERN isr50_handler_c]
[EXTERN apic_timer_handler_c]
[EXTERN ipi_resched_handler_c]
[EXTERN ipi_tlb_handler_c]
[EXTERN ipi_stop_handler_c]

; Wystawiamy adresy "łapaczy" dla tablicy IDT
global isr32
global isr33
global isr44
global isr50
global shared_stub_table
[EXTERN shared_irq_c]
global isr_spurious
global isr48
global isr_ipi_resched
global isr_ipi_tlb
global isr_ipi_stop

; Wspólny szkielet łapacza przerwania sprzętowego.
; Od rozdziału 9.1 przerwanie może zastać procesor w pierścieniu 3. Procesor sam podmienia
; wtedy CS i SS (oraz stos - bierze go z TSS), ale rejestry DS i ES zostają "użytkownika".
; Dlatego każdy łapacz zapisuje je, ładuje segmenty danych jądra, a na końcu odtwarza.
%macro IRQ_STUB 2
%1:
    pusha                   ; Osiem rejestrów ogólnego przeznaczenia
    push ds
    push es
    mov ax, 0x10            ; Segment danych jądra
    mov ds, ax
    mov es, ax
    call %2                 ; Właściwa obsługa w C
    pop es
    pop ds
    popa
    iretd                   ; Powrót tam, skąd przyszliśmy - do jądra albo do pierścienia 3
%endmacro

IRQ_STUB isr32, timer_handler_c         ; IRQ0  - zegar PIT
IRQ_STUB isr33, keyboard_handler_c      ; IRQ1  - klawiatura
IRQ_STUB isr44, mouse_handler_c         ; IRQ12 - mysz PS/2
IRQ_STUB isr50, isr50_handler_c         ; Dzwonek testowy

; LINIE WSPÓLNE
; Urządzenia PCI dostają linię przerwania od BIOS-u i często DZIELĄ ją z innymi. Dla każdej
; z szesnastu linii generujemy więc mały łapacz, który przekazuje numer linii do jednej funkcji
; w C - a ta odpytuje po kolei wszystkie urządzenia zapisane do tej linii (irqchip.c).
%macro SHARED_STUB 1
isr_shared_%1:
    pusha
    push ds
    push es
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    push dword %1           ; Argument: numer linii
    call shared_irq_c
    add esp, 4
    pop es
    pop ds
    popa
    iretd
%endmacro

%assign line 0
%rep 16
SHARED_STUB line
%assign line line+1
%endrep

; Tablica adresów tych łapaczy - C wybiera z niej właściwy po numerze linii
shared_stub_table:
%assign line 0
%rep 16
    dd isr_shared_ %+ line
%assign line line+1
%endrep

IRQ_STUB isr48, apic_timer_handler_c    ; Licznik Local APIC (wektor 0x30)
IRQ_STUB isr_ipi_resched, ipi_resched_handler_c   ; Goniec "obudź się" (0xFC)
IRQ_STUB isr_ipi_tlb, ipi_tlb_handler_c           ; Goniec "zapomnij adres" (0xFD)
IRQ_STUB isr_ipi_stop, ipi_stop_handler_c         ; Goniec "stój" (0xFE)

; Fałszywy alarm Local APIC: nic nie robimy i - wyjątkowo - nie wysyłamy "obsłużone"
isr_spurious:
    iretd

; =====================================================================
; WYWOŁANIA SYSTEMOWE (przerwanie 0x80 = 128)
; Ten łapacz uruchamia nie sprzęt, lecz sam program użytkownika rozkazem "int 0x80".
; W odróżnieniu od zwykłych przerwań przekazujemy funkcji w C adres zapisanego stanu:
; stamtąd odczyta ona numer usługi i argumenty, i tam wpisze wynik.
; =====================================================================
[EXTERN syscall_handler_c]
global isr128
isr128:
    pusha
    push ds
    push es
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    push esp                    ; Argument dla C: adres zapisanego stanu (SyscallFrame)
    call syscall_handler_c
    add esp, 4
    pop es
    pop ds
    popa                        ; EAX dostaje wartość, którą funkcja w C wpisała do zapisanego stanu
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
    push ds                     ; Segmenty danych przerwanego kodu (jądra albo użytkownika)
    push es
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    push esp                    ; Argument dla C: adres, pod którym leży cały zapisany stan
    call exception_handler_c
    add esp, 4                  ; Zdejmujemy argument
    pop es
    pop ds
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
