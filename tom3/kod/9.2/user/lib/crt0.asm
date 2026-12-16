; --- PLIK: user/lib/crt0.asm ---
; Pierwsze i ostatnie instrukcje każdego programu użytkownika.
; Jądro skacze pod adres wejścia zapisany w pliku ELF - czyli tutaj. Wołamy main,
; a to, co main zwróci, oddajemy jądru jako kod zakończenia programu.
[BITS 32]
[EXTERN main]

section .text.start
global _start
_start:
    call main                   ; int main(void)

    mov ebx, eax                ; Wynik funkcji main (rejestr EAX) staje się kodem zakończenia
    mov eax, 8                  ; SYS_EXIT
    int 0x80

.never:                         ; Tu nie powinniśmy nigdy dotrzeć: jądro nie wraca z SYS_EXIT
    jmp .never
