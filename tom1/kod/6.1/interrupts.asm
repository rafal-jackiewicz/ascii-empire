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
; --- PLIK: interrupts.asm (dodajemy na końcu) ---

[EXTERN timer_handler_c]    ; Szukaj tej funkcji w kodzie C
global isr32                ; Udostępnij nazwę dla tablicy IDT

; Kod wywoływany przez sprzętowy zegar PIT (IRQ0)
isr32:
    pusha                   ; Zamrażamy stan gry (zapisujemy rejestry)
    call timer_handler_c    ; Idziemy postawić kreskę na tablicy w C!
    popa                    ; Odtwarzamy stan gry
    iretd                   ; Wracamy do głównej pętli!
; --- PLIK: interrupts.asm (dodajemy na końcu) ---

[EXTERN keyboard_handler_c] ; Nasza nowa funkcja w C
global isr33                ; Udostępniamy numer 33 dla tablicy IDT

; Kod wywoływany przez sprzętowy kontroler klawiatury (IRQ1)
isr33:
    pusha                   ; Zabezpieczamy stan gry
    call keyboard_handler_c ; Czytamy kod wciśniętego klawisza i przesuwamy Osadnika
    popa                    ; Odtwarzamy stan
    iretd                   ; Wracamy do głównej pętli gry!
; --- PLIK: interrupts.asm (dodajemy na końcu) ---

[EXTERN mouse_handler_c]    ; Funkcja C, którą zaraz napiszemy
global isr44                ; Wystawiamy numer 44 (Mysz) na zewnątrz

isr44:
    pusha                   ; Zabezpiecz stan gry
    call mouse_handler_c    ; Zbierz fragment telegramu
    popa                    ; Odtwórz stan gry
    iretd                   ; Wróć do rysowania
