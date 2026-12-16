; --- PLIK: src/interrupts.asm ---
; Łapacze przerwań, wyjątków i wywołań systemowych - wersja 64-bitowa.
;
; Trzy różnice wobec wersji 32-bitowej:
;   1. Nie ma rozkazu pusha/popa. Rejestrów ogólnego przeznaczenia jest teraz szesnaście
;      i każdy trzeba odłożyć osobno (makra PUSH_ALL / POP_ALL).
;   2. Argumenty dla funkcji w C podajemy w REJESTRACH (pierwszy w RDI), nie na stosie.
;   3. Procesor ZAWSZE odkłada pięć wartości (SS, RSP, RFLAGS, CS, RIP) - także wtedy, gdy
;      przerwanie zastało go w pierścieniu 0. W 32 bitach SS i ESP pojawiały się tylko przy
;      przejściu z pierścienia 3. Powrót to iretq, a nie iretd.
; Rejestrów DS i ES nie zapisujemy: w trybie 64-bitowym procesor ich nie używa.
[BITS 64]

[EXTERN timer_handler_c]
[EXTERN keyboard_handler_c]
[EXTERN mouse_handler_c]
[EXTERN isr50_handler_c]
[EXTERN apic_timer_handler_c]
[EXTERN ipi_resched_handler_c]
[EXTERN ipi_tlb_handler_c]
[EXTERN ipi_stop_handler_c]
[EXTERN shared_irq_c]
[EXTERN syscall_handler_c]
[EXTERN exception_handler_c]

global isr32
global isr33
global isr44
global isr50
global shared_stub_table
global msi_stub_table
global isr_spurious
global isr48
global isr_ipi_resched
global isr_ipi_tlb
global isr_ipi_stop
global isr128
global exception_stubs

; Piętnaście rejestrów (szesnasty, RSP, zapisał już procesor). Kolejność musi zgadzać się
; ze strukturami ExceptionFrame (panic.h) i SyscallFrame (syscall.h) - czytanymi od końca,
; bo stos rośnie w dół: ostatni odłożony rejestr jest pierwszym polem struktury.
%macro PUSH_ALL 0
    push rax
    push rcx
    push rdx
    push rbx
    push rbp
    push rsi
    push rdi
    push r8
    push r9
    push r10
    push r11
    push r12
    push r13
    push r14
    push r15
%endmacro

%macro POP_ALL 0
    pop r15
    pop r14
    pop r13
    pop r12
    pop r11
    pop r10
    pop r9
    pop r8
    pop rdi
    pop rsi
    pop rbp
    pop rbx
    pop rdx
    pop rcx
    pop rax
%endmacro

; REJESTR GS I ROZKAZ SWAPGS (od rozdziału 10.3)
; Rozkaz syscall nie zmienia stosu, więc jądro musi mieć sposób, by w pierwszym rozkazie obsługi
; znaleźć SWOJE dane, nie mając żadnego wolnego rejestru. Tym sposobem jest rejestr segmentowy GS:
; jego baza wskazuje w jądrze strukturę PerCpu bieżącego procesora (syscall.c). Program użytkownika
; ma w GS własną bazę; rozkaz swapgs zamienia jedną na drugą.
; Zasada, której pilnuje każde wejście do jądra i każde wyjście:
;       w pierścieniu 0 GS należy do jądra, w pierścieniu 3 - do programu.
; Przerwanie może zastać procesor w obu pierścieniach, więc łapacz sprawdza zapisany CS:
; jeśli jego dwa najmłodsze bity to 3, przyszliśmy z programu i trzeba zamienić GS.
; Parametr makra: gdzie (licząc od RSP) leży zapisany CS.
%macro SWAPGS_IF_FROM_USER 1
    test qword [rsp + %1], 3
    jz %%from_kernel
    swapgs
%%from_kernel:
%endmacro

section .text

; Wspólny szkielet łapacza przerwania sprzętowego.
; Rozkaz cld: umowa wywołań wymaga, by flaga kierunku była wyzerowana, a przerwany kod
; mógł ją właśnie ustawić.
%macro IRQ_STUB 2
%1:
    SWAPGS_IF_FROM_USER 8   ; Na stosie: RIP, CS, RFLAGS, RSP, SS - CS jest drugi
    PUSH_ALL
    cld
    call %2                 ; Właściwa obsługa w C
    POP_ALL
    SWAPGS_IF_FROM_USER 8   ; Wracamy do programu? Oddajemy mu jego GS.
    iretq                   ; Powrót tam, skąd przyszliśmy - do jądra albo do pierścienia 3
%endmacro

IRQ_STUB isr32, timer_handler_c         ; IRQ0  - zegar PIT
IRQ_STUB isr33, keyboard_handler_c      ; IRQ1  - klawiatura
IRQ_STUB isr44, mouse_handler_c         ; IRQ12 - mysz PS/2
IRQ_STUB isr50, isr50_handler_c         ; Dzwonek testowy

; LINIE WSPÓLNE: szesnaście małych łapaczy, każdy przekazuje numer swojej linii
; do jednej funkcji w C (irqchip.c)
%macro SHARED_STUB 1
isr_shared_%1:
    SWAPGS_IF_FROM_USER 8
    PUSH_ALL
    cld
    mov edi, %1             ; Argument: numer linii (pierwszy argument = rejestr RDI)
    call shared_irq_c
    POP_ALL
    SWAPGS_IF_FROM_USER 8
    iretq
%endmacro

%assign line 0
%rep 16
SHARED_STUB line
%assign line line+1
%endrep

; WIADOMOŚCI MSI (rozdział 12.4): osiem łapaczy dla wektorów 0x40-0x47. Każdy przekazuje
; numer swojego miejsca do funkcji msi_irq_c (msi.c).
[EXTERN msi_irq_c]
%macro MSI_STUB 1
isr_msi_%1:
    SWAPGS_IF_FROM_USER 8
    PUSH_ALL
    cld
    mov edi, %1
    call msi_irq_c
    POP_ALL
    SWAPGS_IF_FROM_USER 8
    iretq
%endmacro

%assign line 0
%rep 8
MSI_STUB line
%assign line line+1
%endrep

IRQ_STUB isr48, apic_timer_handler_c    ; Licznik Local APIC (wektor 0x30)
IRQ_STUB isr_ipi_resched, ipi_resched_handler_c   ; Goniec "obudź się" (0xFC)
IRQ_STUB isr_ipi_tlb, ipi_tlb_handler_c           ; Goniec "zapomnij adres" (0xFD)
IRQ_STUB isr_ipi_stop, ipi_stop_handler_c         ; Goniec "stój" (0xFE)

; Fałszywy alarm Local APIC: nic nie robimy i - wyjątkowo - nie wysyłamy "obsłużone"
isr_spurious:
    iretq

; =====================================================================
; WYWOŁANIA SYSTEMOWE, DROGA STARA: przerwanie 0x80 = 128
; Zostaje dla porównania (program "pomiar" mierzy obie drogi) i dla starych programów.
; =====================================================================
isr128:
    SWAPGS_IF_FROM_USER 8
    PUSH_ALL
    cld
    mov rdi, rsp                ; Argument dla C: adres zapisanego stanu (SyscallFrame)
    call syscall_handler_c
    POP_ALL                     ; RAX dostaje wartość, którą funkcja w C wpisała do zapisanego stanu
    SWAPGS_IF_FROM_USER 8
    iretq

; =====================================================================
; WYWOŁANIA SYSTEMOWE, DROGA NOWA: rozkaz syscall
;
; Rozkaz "int 0x80" każe procesorowi zajrzeć do IDT, sprawdzić prawa bramy, zajrzeć do TSS po
; nowy stos, odłożyć na niego pięć wartości i załadować dwa segmenty. Rozkaz syscall robi
; absolutne minimum:
;       RCX <- RIP (adres powrotu)          R11 <- RFLAGS
;       RIP <- rejestr LSTAR                RFLAGS <- RFLAGS bez bitów z rejestru FMASK
;       CS i SS <- stałe z rejestru STAR
; Nie dotyka pamięci ani razu - i NIE ZMIENIA STOSU. Lądujemy w pierścieniu 0 z wierzchołkiem
; stosu programu w RSP. Pierwsze trzy rozkazy niżej naprawiają to, korzystając z rejestru GS.
; Przerwania są w tym czasie wyłączone (FMASK gasi bit IF): przerwanie obsłużone na stosie
; wskazanym przez program byłoby katastrofą.
;
; Potem układamy na stosie jądra DOKŁADNIE taką ramkę, jaką przy "int 0x80" ułożyłby procesor,
; dzięki czemu funkcja syscall_handler_c nie wie, którą drogą przyszło wywołanie.
; =====================================================================
global syscall_entry
syscall_entry:
    swapgs                      ; GS wskazuje teraz strukturę PerCpu tego procesora
    mov [gs:8], rsp             ; PerCpu.user_rsp: przechowalnia na wierzchołek stosu programu
    mov rsp, [gs:0]             ; PerCpu.kernel_stack: stos jądra bieżącego wątku

    push qword 0x1B             ; SS programu
    push qword [gs:8]           ; RSP programu
    push r11                    ; RFLAGS programu (zachował je rozkaz syscall)
    push qword 0x23             ; CS programu
    push rcx                    ; RIP programu: adres rozkazu tuż za syscall
    PUSH_ALL
    cld
    mov rdi, rsp
    call syscall_handler_c

    cli                         ; Od tej chwili do sysret nic nie może nam przerwać
    POP_ALL
    pop rcx                     ; Rozkaz sysret bierze adres powrotu z RCX...
    add rsp, 8                  ; (CS pomijamy - sysret ustawi go sam)
    pop r11                     ; ...a flagi z R11
    pop rsp                     ; Wierzchołek stosu programu. Od teraz znów stoimy na cudzym stosie!
    swapgs                      ; GS wraca do programu
    o64 sysret                  ; Z powrotem do pierścienia 3

; =====================================================================
; WYJĄTKI PROCESORA (numery 0-31)
; Przy niektórych wyjątkach procesor sam odkłada "kod błędu", przy innych nie.
; Tam gdzie kodu nie ma, dokładamy sztuczne zero - funkcja w C zawsze widzi ten sam układ.
; =====================================================================
%macro EXC_BEZ_KODU 1
exc%1:
    push qword 0            ; Sztuczny kod błędu
    push qword %1           ; Numer wyjątku
    jmp exc_common
%endmacro

%macro EXC_Z_KODEM 1
exc%1:
    push qword %1           ; Numer wyjątku (kod błędu odłożył już procesor)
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
    SWAPGS_IF_FROM_USER 24      ; Nad RIP leżą jeszcze numer wyjątku i kod błędu: CS jest czwarty
    PUSH_ALL
    cld
    mov rdi, rsp                ; Argument dla C: adres, pod którym leży cały zapisany stan
    call exception_handler_c
    POP_ALL
    add rsp, 16                 ; Zdejmujemy numer wyjątku i kod błędu (dwa razy po 8 bajtów)
    SWAPGS_IF_FROM_USER 8
    iretq

; Tablice adresów łapaczy - kod w C wpisuje je do IDT w pętli. Adres ma teraz 8 bajtów (dq).
section .data
align 8
shared_stub_table:
%assign line 0
%rep 16
    dq isr_shared_ %+ line
%assign line line+1
%endrep

msi_stub_table:
%assign line 0
%rep 8
    dq isr_msi_ %+ line
%assign line line+1
%endrep

exception_stubs:
%assign i 0
%rep 32
    dq exc %+ i
%assign i i+1
%endrep
