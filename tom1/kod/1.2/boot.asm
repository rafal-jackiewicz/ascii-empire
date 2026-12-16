; --- PLIK: boot.asm ---
; Nasz Bootloader - pierwsze 512 bajtów "ASCII Empire".

[BITS 16]           ; Informujemy asembler, że pracujemy w 16-bitowym trybie rzeczywistym.
                    ; Każdy procesor x86 startuje w tym trybie dla wstecznej kompatybilności.

[ORG 0x7C00]        ; Mówimy asemblerowi: "Zakładaj, że BIOS wrzuci ten kod do RAM-u 
                    ; dokładnie pod adres 0x7C00. Obliczaj przesunięcia względem tego miejsca."

start:
    ; 1. Przygotowanie farby i płótna dla Osadnika
    mov ah, 0x0E    ; Do rejestru AH procesora wpisujemy wartość 0x0E.
                    ; Jest to tajny kod dla BIOS-u, który oznacza: "Funkcja Teletype Output" 
                    ; (czyli wypisz znak na ekran i przesuń kursor).
    
    mov al, 'S'     ; Do rejestru AL wpisujemy znak 'S' - naszego Osadnika.

    ; 2. Zlecenie zadania Golemowi
    int 0x10        ; Wywołujemy Przerwanie (Interrupt) numer 0x10 (usługi wideo BIOS).
                    ; BIOS patrzy: "Aha, AH to 0x0E, a AL to 'S'. Rysuję 'S' na ekranie!".

    ; 3. Zatrzymanie czasu (Pętla gry)
hang:
    jmp hang        ; Skocz (jmp = jump) do etykiety 'hang'. I tak w nieskończoność.
                    ; Bez tej nieskończonej pętli, procesor po wypisaniu 'S' poszedłby 
                    ; w głąb pamięci RAM, zaczął czytać puste śmieci i system by się zawiesił.

; 4. Formalności i Magiczna Pieczęć (Boot Signature)
times 510-($-$$) db 0   ; Ta komenda ("times") wypełnia resztę pliku zerami (db 0), 
                        ; tak, by zajęte było dokładnie 510 bajtów (numery 0–509).

dw 0xAA55               ; Na sam koniec (bajty nr 510 i 511, czyli dwa ostatnie) dodajemy woskową pieczęć: 0xAA55.
                        ; "dw" oznacza Define Word (wstaw dwa bajty). 
                        ; Teraz BIOS uzna nasz kod za prawidłowy sektor rozruchowy!
