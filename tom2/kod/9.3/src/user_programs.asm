; --- PLIK: src/user_programs.asm ---
; Programy użytkownika wklejone w jądro jako zwykłe dane.
; Dyrektywa incbin wstawia w to miejsce zawartość pliku, bajt w bajt.
[BITS 32]
section .rodata

%macro PROGRAM 1
global program_%1_start
global program_%1_end
program_%1_start:
    %defstr PROGRAM_NAME %1                                 ; Nazwa jako napis...
    %strcat PROGRAM_FILE "build/user/", PROGRAM_NAME, ".bin" ; ...sklejona w ścieżkę do pliku
    incbin PROGRAM_FILE
program_%1_end:
%endmacro

PROGRAM wedrowiec
PROGRAM szpieg
PROGRAM bunt_cli
PROGRAM bunt_jadro
PROGRAM bunt_null
