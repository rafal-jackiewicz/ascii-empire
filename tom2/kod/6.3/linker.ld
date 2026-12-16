/* --- PLIK: linker.ld ---
 * Skrypt Linkera dla jądra mieszkającego w górnej połowie przestrzeni adresowej.
 *
 * Jądro ma teraz DWA adresy:
 *   - fizyczny (LMA, "load address"):  od 1 MB       - tam wczytuje je GRUB,
 *   - wirtualny (VMA):                 od 0xC0100000 - pod takim adresem działa kod.
 */
ENTRY(_start)

KERNEL_BASE = 0xC0000000;       /* O tyle adresy wirtualne jądra różnią się od fizycznych */

SECTIONS
{
    . = 0x100000;
    _kernel_physical_start = .;

    /* Kod startowy działa, ZANIM włączymy stronicowanie, więc musi być zlinkowany
       pod adresem fizycznym. Tu trafia też nagłówek Multiboot (pierwsze 8 KB pliku). */
    .boot : {
        KEEP(*(.multiboot))
        *(.boot)
    }

    /* Od tego miejsca licznik adresów przeskakuje o 3 GB w górę... */
    . += KERNEL_BASE;

    /* ...ale AT(...) każe załadować sekcję pod adres fizyczny (o 3 GB niższy) */
    .text ALIGN(4096) : AT(ADDR(.text) - KERNEL_BASE) {
        *(.text .text.*)
    }

    .rodata ALIGN(4096) : AT(ADDR(.rodata) - KERNEL_BASE) {
        *(.rodata .rodata.*)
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

    /* Kod startowy odwzorowuje tylko pierwsze 4 MB pamięci - jądro musi się w nich zmieścić */
    ASSERT(_kernel_end - KERNEL_BASE < 0x400000, "Jadro nie miesci sie w pierwszych 4 MB!")

    /DISCARD/ : {
        *(.eh_frame)
        *(.comment)
        *(.note .note.*)
    }
}
