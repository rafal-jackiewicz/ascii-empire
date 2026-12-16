; --- PLIK: user/lib/crt0.asm ---
; Pierwsze i ostatnie instrukcje każdego programu użytkownika - wersja 64-bitowa.
; Jądro skacze pod adres wejścia zapisany w pliku ELF - czyli tutaj. Wołamy main,
; a to, co main zwróci, oddajemy jądru jako kod zakończenia programu.
[BITS 64]
[EXTERN main]

section .text.start
global _start
_start:
    call main                   ; int main(void)
    mov edi, eax                ; Wynik funkcji main (rejestr EAX) staje się pierwszym argumentem...
    mov eax, 8                  ; ...wywołania SYS_EXIT
    int 0x80
.never:                         ; Tu nie powinniśmy nigdy dotrzeć: jądro nie wraca z SYS_EXIT
    jmp .never
