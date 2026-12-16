; --- PLIK: src/switch.asm ---
; Przełączanie kontekstu w 64 bitach.
[BITS 64]

; void context_switch(Task* from, Task* to);
;
; Zasada bez zmian: stary wątek zostawia swoje rejestry na WŁASNYM stosie, zapisujemy
; wierzchołek tego stosu w jego strukturze Task i przesiadamy się na stos nowego wątku.
;
; Zmieniła się umowa wywołań (System V AMD64):
;   - argumenty przychodzą w rejestrach: from = RDI, to = RSI,
;   - funkcja musi oddać nietknięte RBX, RBP oraz R12-R15. Sześć rejestrów zamiast czterech;
;     RSI i RDI, których pilnowaliśmy w 32 bitach, wolno teraz dowolnie zmieniać.
section .text
global context_switch
context_switch:
    push rbp                ; Sześć rejestrów starego wątku ląduje na JEGO stosie
    push rbx
    push r12
    push r13
    push r14
    push r15

    mov [rdi], rsp          ; from->rsp = wierzchołek stosu (rsp to pierwsze pole struktury Task)
    mov rsp, [rsi]          ; RSP = to->rsp ... i od tej chwili jesteśmy na stosie nowego wątku!

    pop r15                 ; Zdejmujemy sześć rejestrów, które nowy wątek zostawił tu,
    pop r14                 ; gdy sam był zatrzymywany
    pop r13
    pop r12
    pop rbx
    pop rbp
    ret                     ; Adres powrotu też leży na stosie nowego wątku
