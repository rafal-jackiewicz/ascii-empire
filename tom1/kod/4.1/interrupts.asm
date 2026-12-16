; --- PLIK: interrupts.asm ---
[BITS 32]

; Informujemy asembler, że ta funkcja leży w pliku C
[EXTERN isr50_handler_c] 

; Wystawiamy naszego "łapacza" na zewnątrz, by Linker go znalazł
global isr50 

; To jest kod dla sztucznego, testowego przerwania nr 50
isr50:
    pusha                   ; Zabezpieczamy stan fabryki: zapisujemy na stos wszystkie rejestry!
    
    call isr50_handler_c    ; Z dzwonkiem dzwonimy do naszego Architekta (funkcji w C)
    
    popa                    ; Odtwarzamy stan fabryki (przywracamy rejestry)
    iretd                   ; Magiczna instrukcja "Interrupt Return" - wracamy do gry!
