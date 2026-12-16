; --- PLIK: src/user_programs.asm ---
; Programy użytkownika wklejone w jądro jako zwykłe dane.
; Dyrektywa incbin wstawia w to miejsce zawartość pliku, bajt w bajt.
[BITS 32]
section .rodata

global program_wedrowiec_start
global program_wedrowiec_end
program_wedrowiec_start:
    incbin "build/user/wedrowiec.bin"
program_wedrowiec_end:

global program_szpieg_start
global program_szpieg_end
program_szpieg_start:
    incbin "build/user/szpieg.bin"
program_szpieg_end:
