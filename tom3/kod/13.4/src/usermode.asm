; --- PLIK: src/usermode.asm ---
; Brama do pierścienia 3 - wersja 64-bitowa.
[BITS 64]

; void enter_user_mode(uptr entry, uptr user_stack);      entry = RDI, user_stack = RSI
;
; Sztuczka ta sama co w tomie 2: udajemy POWRÓT z przerwania. Układamy na stosie pięć wartości,
; które procesor odłożyłby sam, i wykonujemy iretq.
section .text
global enter_user_mode
enter_user_mode:
    push qword 0x1B             ; SS  użytkownika (dane: 0x18 | 3)
    push rsi                    ; RSP użytkownika
    pushfq                      ; RFLAGS...
    pop rax
    or rax, 0x200               ; ...z włączonymi przerwaniami (bit IF)
    and rax, ~0x3000            ; ...i poziomem IOPL = 0: żadnych rozkazów cli/sti/in/out
    push rax
    push qword 0x23             ; CS  użytkownika (kod 64-bitowy: 0x20 | 3)
    push rdi                    ; RIP

    ; Program nie powinien dostać w spadku niczego, co jądro zostawiło w rejestrach.
    ; W 32 bitach było ich osiem, teraz szesnaście - zerujemy wszystkie poza RSP.
    xor eax, eax                ; Zapis do połowy 32-bitowej zeruje cały rejestr 64-bitowy
    xor ebx, ebx
    xor ecx, ecx
    xor edx, edx
    xor esi, esi
    xor edi, edi
    xor ebp, ebp
    xor r8d, r8d
    xor r9d, r9d
    xor r10d, r10d
    xor r11d, r11d
    xor r12d, r12d
    xor r13d, r13d
    xor r14d, r14d
    xor r15d, r15d
    cli                         ; Między swapgs a iretq nie może wejść żadne przerwanie
    swapgs                      ; Wychodzimy do pierścienia 3: GS przechodzi w ręce programu (patrz interrupts.asm)
    iretq                       ; "Powrót" - tak naprawdę pierwsze wejście do pierścienia 3
