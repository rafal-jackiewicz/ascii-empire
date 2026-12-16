/* --- PLIK: linker.ld ---
 * Skrypt Linkera: plan, według którego kawałki skompilowanych plików
 * zostaną ułożone w pamięci. Zastępuje dawne "-Ttext 0x10000".
 */
ENTRY(_start)

SECTIONS
{
    /* Bootloader wczytuje jądro pod adres 0x10000 (64 KB) */
    . = 0x10000;

    /* KOD. Sekcja .text.entry (plik kernel_entry.asm) musi być pierwsza:
       bootloader skacze dokładnie pod adres 0x10000. */
    .text : {
        *(.text.entry)
        *(.text .text.*)
    }

    /* STAŁE: napisy i tablice tylko do odczytu */
    .rodata : {
        *(.rodata .rodata.*)
    }

    /* ZMIENNE z wartością początkową */
    .data : {
        *(.data .data.*)
    }

    /* ZMIENNE bez wartości początkowej. Nie zajmują miejsca w pliku;
       kernel_entry.asm zeruje ten obszar przed wejściem do main(). */
    .bss : {
        __bss_start = .;
        *(.bss .bss.*)
        *(COMMON)
        __bss_end = .;
    }

    _kernel_end = .;

    /* Sekcje, których na gołym metalu nie potrzebujemy */
    /DISCARD/ : {
        *(.eh_frame)
        *(.comment)
        *(.note .note.*)
    }
}
