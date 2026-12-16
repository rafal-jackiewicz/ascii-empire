; --- PLIK: src/interrupts.asm ---
[BITS 32]

; Funkcje obsługi napisane w C (pliki timer.c, keyboard.c, mouse.c, idt.c)
[EXTERN timer_handler_c]
[EXTERN keyboard_handler_c]
[EXTERN mouse_handler_c]
[EXTERN isr50_handler_c]

; Wystawiamy adresy "łapaczy" dla tablicy IDT
global isr32
global isr33
global isr44
global isr50

; IRQ0 - Zegar PIT (Przerwanie 32)
isr32:
    pusha                   ; Zamrażamy stan gry (zapisujemy rejestry)
    call timer_handler_c    ; Stawiamy kreskę na tablicy w C
    popa                    ; Odtwarzamy stan gry
    iretd                   ; Wracamy do głównej pętli!

; IRQ1 - Klawiatura (Przerwanie 33)
isr33:
    pusha
    call keyboard_handler_c ; Zgłaszamy zdarzenie do Kolejki
    popa
    iretd

; IRQ12 - Mysz PS/2 (Przerwanie 44)
isr44:
    pusha
    call mouse_handler_c    ; Zbieramy fragment telegramu
    popa
    iretd

; Dzwonek Testowy (Przerwanie 50)
isr50:
    pusha
    call isr50_handler_c
    popa
    iretd
