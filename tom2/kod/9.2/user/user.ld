/* --- PLIK: user/user.ld ---
 * Skrypt Linkera dla programów użytkownika: wszystko od adresu 0x00400000.
 */
ENTRY(_start)

SECTIONS
{
    . = 0x00400000;

    .text : {
        *(.text.start)          /* crt0.asm: musi być pierwszy */
        *(.text .text.*)
    }
    .rodata : { *(.rodata .rodata.*) }
    .data   : { *(.data .data.*) }
    .bss    : { *(.bss .bss.*) *(COMMON) }

    /DISCARD/ : { *(.eh_frame) *(.comment) *(.note .note.*) }
}
