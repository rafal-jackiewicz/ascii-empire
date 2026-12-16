; --- PLIK: kernel_entry.asm ---
; Ten mały plik jest "pomostem" między asemblerem a językiem C.

[BITS 32]           ; Jesteśmy już w fabryce. Używamy Trybu Chronionego!

[EXTERN main]       ; Funkcja main() z pliku src/main.c
[EXTERN __bss_start] ; Początek obszaru zmiennych globalnych bez wartości początkowej
[EXTERN _end]       ; Koniec tego obszaru (oba symbole podaje nam Linker)

global _start       ; Definiujemy punkt wejścia, by Linker wiedział, od czego zacząć.
_start:
    ; Sprzątanie biurka Architekta: język C zakłada, że zmienne globalne
    ; bez wartości początkowej startują jako ZERO. Nikt tego za nas nie zrobi!
    mov edi, __bss_start    ; Od tego adresu...
    mov ecx, _end
    sub ecx, edi            ; ...tyle bajtów...
    xor eax, eax            ; ...wypełniamy zerami
    rep stosb

    call main       ; Brygadzista wzywa Architekta! Procesor przeskakuje do kodu w C.

    jmp $           ; Jeśli funkcja main() kiedykolwiek by się zakończyła,
                    ; "jmp $" (skok w to samo miejsce) zamraża maszynę w nieskończonej pętli.
