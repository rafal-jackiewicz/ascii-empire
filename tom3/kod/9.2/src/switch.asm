; --- PLIK: src/switch.asm ---
; Przełączanie kontekstu: serce wielozadaniowości w kilkunastu rozkazach.
[BITS 32]

; void context_switch(Task* from, Task* to);
;
; Zatrzymuje wątek 'from' i wznawia wątek 'to'. Z punktu widzenia wątku 'from'
; to zwykła funkcja: wywołuje ją i... kiedyś z niej wraca. W międzyczasie procesor
; wykonuje inne wątki.
;
; Umowa między funkcjami w C (cdecl) mówi, że funkcja może dowolnie zmieniać rejestry
; EAX, ECX i EDX, ale EBX, ESI, EDI i EBP musi oddać nietknięte. Dlatego wystarczy
; zapisać tylko te cztery - o resztę kompilator zadbał sam, zanim nas wywołał.
global context_switch
context_switch:
    mov eax, [esp + 4]      ; EAX = from
    mov edx, [esp + 8]      ; EDX = to

    push ebp                ; Cztery rejestry starego wątku lądują na JEGO stosie
    push ebx
    push esi
    push edi

    mov [eax], esp          ; from->esp = wierzchołek stosu (esp to pierwsze pole struktury Task)
    mov esp, [edx]          ; ESP = to->esp ... i od tej chwili jesteśmy na stosie nowego wątku!

    pop edi                 ; Zdejmujemy cztery rejestry, które nowy wątek zostawił tu,
    pop esi                 ; gdy sam był zatrzymywany
    pop ebx
    pop ebp

    ret                     ; Adres powrotu też leży na stosie nowego wątku:
                            ; wracamy tam, skąd ON kiedyś wywołał context_switch
