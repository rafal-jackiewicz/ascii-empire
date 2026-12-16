; --- PLIK: kernel_entry.asm ---
; Ten mały plik jest "pomostem" między asemblerem a językiem C.

[BITS 32]           ; Jesteśmy już w fabryce. Używamy Trybu Chronionego!

[EXTERN main]       ; Słowo EXTERN mówi asemblerowi: "Gdzieś tam, w pliku C, 
                    ; znajduje się funkcja o nazwie 'main'. Linker ją zaraz znajdzie".

global _start       ; Definiujemy punkt wejścia, by Linker wiedział, od czego zacząć.
_start:
    call main       ; Brygadzista wzywa Architekta! Procesor przeskakuje do kodu w C.
    
    jmp $           ; Jeśli funkcja main() w grze kiedykolwiek by się zakończyła, 
                    ; "jmp $" (skok w to samo miejsce) zamraża maszynę w nieskończonej pętli.
