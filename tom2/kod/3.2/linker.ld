/* --- PLIK: linker.ld ---
 * Skrypt Linkera dla jądra wczytywanego przez GRUB.
 */
ENTRY(_start)

SECTIONS
{
    /* GRUB wczytuje jądro pod adres 1 MB - pierwszy duży, wolny obszar pamięci */
    . = 0x100000;
    _kernel_start = .;

    /* Nagłówek Multiboot musi leżeć w pierwszych 8 KB pliku, więc idzie na sam początek */
    .text : {
        KEEP(*(.multiboot))
        *(.text .text.*)
    }

    .rodata : {
        *(.rodata .rodata.*)
    }

    .data : {
        *(.data .data.*)
    }

    .bss : {
        __bss_start = .;
        *(.bss .bss.*)
        *(COMMON)
        __bss_end = .;
    }

    _kernel_end = .;

    /DISCARD/ : {
        *(.eh_frame)
        *(.comment)
        *(.note .note.*)
    }
}
