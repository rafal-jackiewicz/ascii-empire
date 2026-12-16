; --- PLIK: user/lib/crt0.asm ---
; Pierwsze instrukcje każdego programu użytkownika. Jądro skacze pod adres 0x00400000
; i oczekuje tam kodu - a kompilator C nie obiecuje, że funkcja main znajdzie się na początku.
; Ten kawałek trafia na sam początek programu (sekcja .text.start) i woła main.
[BITS 32]
[EXTERN main]

section .text.start
global _start
_start:
    call main

    ; Funkcja main wróciła, a my nie mamy jeszcze usługi "zakończ program" (pojawi się
    ; w rozdziale 10.4). Program drzemie więc w nieskończoność: SYS_SLEEP na 100 tyknięć.
.park:
    mov eax, 2                  ; SYS_SLEEP
    mov ebx, 100
    int 0x80
    jmp .park
