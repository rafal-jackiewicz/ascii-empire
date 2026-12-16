; --- PLIK: boot.asm ---
[BITS 16]
[ORG 0x7C00]

start:
    ; 0. Higiena trybu rzeczywistego: BIOS nie gwarantuje stanu rejestrów
    ; segmentowych ani stosu — ustawiamy je sami.
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, 0x7C00

    ; 0b. Włączamy linię A20 (dostęp do RAM powyżej 1 MB — potrzebne od Rozdziału 7).
    in al, 0x92
    or al, 2
    out 0x92, al

    ; 1. Blokujemy przerwania sprzętowe. Strażnik zamyka bramę.
    ; W trakcie zmiany trybu nie mielibyśmy ich czym obsłużyć.
    cli                     

    ; 2. Ładujemy naszą Księgę Wieczystą (GDT) do procesora.
    lgdt [gdt_descriptor]   

    ; 3. Pociągamy za dźwignię CR0!
    mov eax, cr0            ; Kopiujemy zawartość rejestru kontrolnego CR0 do EAX
    or eax, 0x1             ; Ustawiamy najmłodszy bit (bit 0) na "1" (to magiczny włącznik Trybu Chronionego!)
    mov cr0, eax            ; Wrzucamy zmodyfikowaną wartość z powrotem do CR0

    ; 4. Przeskakujemy w przyszłość! 
    ; Wykonujemy tzw. "daleki skok" (far jump) do naszego nowego segmentu kodu.
    ; Wpisujemy "0x08", ponieważ tam w naszej GDT zaczyna się definicja Segmentu Kodu.
    jmp 0x08:init_pm        

[BITS 32]                   ; OD TEGO MOMENTU ASEMBLER GENERUJE KOD 32-BITOWY!
init_pm:
    ; W TYM MIEJSCU JESTEŚMY W PEŁNOPRAWNYM TRYBIE 32-BITOWYM!
    ; KRYTYCZNE: przeładuj rejestry segmentowe selektorem DANYCH (0x10) i ustaw
    ; prawdziwy stos 32-bit. Bez tego dane i stos trzymałyby się starych, 16-bitowych
    ; ustawień (limit 64 KB) — prędzej czy później skończyłoby się to Triple Fault.
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax
    mov esp, 0x90000

    ; Zatrzymujemy na razie procesor w nieskończonej pętli.
    jmp $

; ====================================================================
; NASZA KSIĘGA WIECZYSTA (Global Descriptor Table - GDT)
; ====================================================================
gdt_start:

gdt_null:                   ; 1. Wymagany wpis pusty (8 bajtów zer)
    dd 0x0                  ; dd = define double word (4 bajty)
    dd 0x0

gdt_code:                   ; 2. Segment Kodu (Pokrywa całe 4 GB)
    dw 0xffff               ; Limit przestrzeni (część 1)
    dw 0x0                  ; Baza (adres początkowy - 0x0)
    db 0x0                  ; Baza ciąg dalszy
    db 10011010b            ; Flagi: "To jest KOD: wolno go wykonywać i czytać"
    db 11001111b            ; Flagi cd. i limit
    db 0x0                  ; Baza na końcu

gdt_data:                   ; 3. Segment Danych (Pokrywa całe 4 GB)
    dw 0xffff               
    dw 0x0                  
    db 0x0                  
    db 10010010b            ; Flagi: "To są DANE, gra może tu czytać i pisać zmienne"
    db 11001111b            
    db 0x0                  
gdt_end:

; Wskaźnik GDT - mała struktura mówiąca procesorowi, gdzie dokładnie leży nasza GDT
gdt_descriptor:
    dw gdt_end - gdt_start - 1  ; Rozmiar Księgi (w bajtach minus 1)
    dd gdt_start                ; Początkowy adres pamięci GDT

; Magiczna Pieczęć BIOS-u (jak zawsze musi być na samym końcu 512-bajtowego sektora)
times 510-($-$$) db 0
dw 0xAA55
