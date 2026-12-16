/* --- PLIK: linker.ld ---
 * Skrypt Linkera dla jądra 64-bitowego.
 *
 * Jądro ma DWA adresy, jak dotąd - zmieniła się tylko odległość między nimi:
 *   - fizyczny (LMA):  od 1 MB                   - tam wczytuje je GRUB,
 *   - wirtualny (VMA): od 0xFFFF800000100000     - pod takim adresem działa kod.
 * 0xFFFF800000000000 to pierwszy adres "górnej połowy" przestrzeni 64-bitowej.
 */
OUTPUT_FORMAT(elf64-x86-64)
ENTRY(_start)

KERNEL_BASE = 0xFFFF800000000000;

SECTIONS
{
    . = 0x100000;
    _kernel_physical_start = .;

    /* Kod startowy działa pod adresami fizycznymi (32-bitowymi), zanim powstaną tablice stron */
    .boot : {
        KEEP(*(.multiboot))
        *(.boot)
    }
    .boot.bss ALIGN(4096) (NOLOAD) : {
        *(.boot.bss)
    }

    . += KERNEL_BASE;

    /* Granice sekcji (wyrównane do stron) czyta vmm.c: każda sekcja dostaje inne prawa dostępu */
    .text ALIGN(4096) : AT(ADDR(.text) - KERNEL_BASE) {
        _text_start = .;
        *(.text .text.*)
        . = ALIGN(4096);
        _text_end = .;
    }
    .rodata ALIGN(4096) : AT(ADDR(.rodata) - KERNEL_BASE) {
        _rodata_start = .;
        *(.rodata .rodata.*)
        . = ALIGN(4096);
        _rodata_end = .;
    }
    .data ALIGN(4096) : AT(ADDR(.data) - KERNEL_BASE) {
        *(.data .data.*)
    }
    .bss ALIGN(4096) : AT(ADDR(.bss) - KERNEL_BASE) {
        __bss_start = .;
        *(.bss .bss.*)
        *(COMMON)
        __bss_end = .;
    }
    _kernel_end = .;            /* Adres WIRTUALNY końca jądra */

    /* Kod startowy odwzorowuje pierwszy gigabajt pamięci - jądro musi się w nim zmieścić */
    ASSERT(_kernel_end - KERNEL_BASE < 0x40000000, "Jadro nie miesci sie w pierwszym gigabajcie!")

    /DISCARD/ : {
        *(.eh_frame)
        *(.comment)
        *(.note .note.*)
    }
}
