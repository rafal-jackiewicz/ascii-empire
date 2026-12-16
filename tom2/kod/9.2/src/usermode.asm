; --- PLIK: src/usermode.asm ---
; Brama do pierścienia 3 oraz maleńki program-buntownik.
[BITS 32]

; void enter_user_mode(unsigned int entry, unsigned int user_stack);
;
; Procesor nie ma rozkazu "przejdź do pierścienia 3". Umie za to WRÓCIĆ do pierścienia 3
; z przerwania - więc udajemy powrót. Układamy na stosie to, co procesor odłożyłby sam,
; gdyby przerwanie zastało go w trybie użytkownika, i wykonujemy iretd.
section .text
global enter_user_mode
enter_user_mode:
    mov ecx, [esp + 4]          ; ECX = adres pierwszej instrukcji programu
    mov edx, [esp + 8]          ; EDX = wierzchołek stosu użytkownika

    mov ax, 0x23                ; Segmenty danych użytkownika (0x20 | 3)
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax

    push dword 0x23             ; SS  użytkownika
    push edx                    ; ESP użytkownika
    pushfd                      ; EFLAGS...
    pop eax
    or eax, 0x200               ; ...z włączonymi przerwaniami (bit IF)
    and eax, 0xFFFFCFFF         ; ...i poziomem IOPL = 0: żadnych rozkazów cli/sti/in/out
    push eax
    push dword 0x1B             ; CS  użytkownika (0x18 | 3)
    push ecx                    ; EIP
    iretd                       ; "Powrót" - tak naprawdę pierwsze wejście do pierścienia 3

; ---------------------------------------------------------------------
; PROGRAM UŻYTKOWNIKA NAPISANY RĘCZNIE W ASEMBLERZE
; Jądro skopiuje ich bajty do strony pod adresem 0x00400000. Kod nie może zakładać,
; gdzie leży w jądrze - dlatego używa tylko skoków względnych i adresów bezwzględnych
; wewnątrz własnej strony.
; ---------------------------------------------------------------------
section .rodata
USER_COUNTER equ 0x00400800     ; Komórka we własnej stronie programu, 2 KB za kodem

; "Buntownik": próbuje wyłączyć przerwania, czyli unieruchomić cały system.
; (Porządne programy piszemy od rozdziału 9.2 w C - patrz katalog user/.)
global user_rebel_start
global user_rebel_end
user_rebel_start:
    mov dword [USER_COUNTER], 1 ; Zostawia ślad, że zaczął...
    cli                         ; ...i sięga po władzę, której nie ma
.forever:
    jmp .forever
user_rebel_end:
