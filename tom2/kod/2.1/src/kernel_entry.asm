; --- PLIK: src/kernel_entry.asm ---
; Ten mały plik jest "pomostem" między asemblerem a językiem C.

[BITS 32]           ; Jesteśmy już w fabryce. Używamy Trybu Chronionego!

[EXTERN main]       ; Funkcja main() z pliku main.c
[EXTERN __bss_start] ; Początek obszaru zmiennych globalnych bez wartości początkowej
[EXTERN __bss_end]  ; Koniec tego obszaru (oba symbole definiuje nasz linker.ld)

; Osobna sekcja: skrypt Linkera (linker.ld) ustawia ją na samym początku jądra,
; więc kolejność plików w poleceniu budującym przestaje mieć znaczenie.
section .text.entry

global _start       ; Punkt wejścia jądra
_start:
    ; Sprzątanie biurka Architekta: język C zakłada, że zmienne globalne
    ; bez wartości początkowej startują jako ZERO. Nikt tego za nas nie zrobi!
    mov edi, __bss_start    ; Od tego adresu...
    mov ecx, __bss_end
    sub ecx, edi            ; ...tyle bajtów...
    xor eax, eax            ; ...wypełniamy zerami
    rep stosb

    call main       ; Brygadzista wzywa Architekta! Procesor przeskakuje do kodu w C.

    jmp $           ; Jeśli funkcja main() kiedykolwiek by się zakończyła,
                    ; "jmp $" (skok w to samo miejsce) zamraża maszynę w nieskończonej pętli.
