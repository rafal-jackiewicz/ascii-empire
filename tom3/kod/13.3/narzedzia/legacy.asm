; --- PLIK: narzedzia/legacy.asm ---
; KOD PIERWSZEGO SEKTORA pamięci USB (rozdział 12.6): 440 bajtów, które wykonają się TYLKO wtedy,
; gdy komputer wystartuje pamięć po staremu - w trybie BIOS ("Legacy"). Firmware UEFI tego kodu
; nie dotyka: ono szuka pliku na partycji. Nasza pamięć startuje wyłącznie przez UEFI, więc
; jedyne, co ten kod robi, to mówi o tym wprost - zamiast zostawić użytkownika z komunikatem
; producenta w rodzaju "Selected boot device failed".
bits 16
org 0x7C00                      ; BIOS wczytuje pierwszy sektor pod adres 0x7C00 i tam skacze

    xor ax, ax
    mov ds, ax
    mov ss, ax
    mov sp, 0x7C00              ; Stos poniżej naszego kodu
    mov ax, 0x0003              ; Usługa BIOS-u int 0x10, funkcja 0: tryb tekstowy 80x25 (czyści ekran)
    int 0x10
    mov si, text
.next:
    lodsb                       ; Kolejny znak napisu do AL
    test al, al
    jz .halt
    mov ah, 0x0E                ; Funkcja 0x0E: wypisz znak z AL i przesuń kursor
    mov bx, 0x0007
    int 0x10
    jmp .next
.halt:
    hlt
    jmp .halt

text: db "ASCII Empire: komputer wystartowal te pamiec w trybie LEGACY (BIOS).", 13, 10
      db "Ta pamiec startuje tylko przez UEFI. W menu startu wybierz pozycje z napisem UEFI.", 13, 10, 0

times 440 - ($ - $$) db 0       ; Dopełnienie: od bajtu 440 zaczynają się pola tablicy partycji
