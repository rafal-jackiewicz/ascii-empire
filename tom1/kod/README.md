# Kod źródłowy do książki "ASCII Empire, Tom 1: Kod Imperium"

Każdy katalog to kompletny, przetestowany stan projektu po danym Punkcie Kontrolnym:

| Katalog | Co działa |
|---|---|
| 1.2 | bootloader wypisujący "S" |
| 2.1 | wejście w Tryb Chroniony |
| 2.2 | jądro w C, napis "Witaj Wodzu!" |
| 3.1 / 3.2 | VESA 1024x768, Ocean / Osadnik i Miasto |
| 4.1 / 4.2 | IDT + PIC / zegar PIT i mrugający Osadnik |
| 5.1 / 5.2 | klawiatura / mysz PS/2 |
| 6.1 | PC Speaker, klawisz B |
| 7.1 | malloc/free, klawisz R |
| 8.1 / 8.2 | sterownik ATA / zapis i odczyt gry (S, L) |
| 9.1 / 9.2 | skan PCI / sterownik PCnet, handel złotem (T) |
| 10.1 | kolejka zdarzeń + podwójne buforowanie |
| 10.2 | wersja ostateczna: ląd, A*, FAT16, UDP/IP |

Budowanie (od etapu 2.2):

    cd 10.2 && ../build-common.sh

Etapy 1.2 i 2.1:  `nasm -f bin boot.asm -o boot.img && truncate -s 1440k boot.img`

Uruchomienie w QEMU:

    qemu-system-i386 -boot a -drive file=ascii-empire.img,format=raw,if=floppy

Sprawdzone z: Debian 11, GCC 10.2.1, NASM 2.15.05, GNU ld 2.35.2, QEMU 5.2.0.

UWAGA: nie uruchamiaj tych obrazów na fizycznym komputerze z dyskiem, na którym są
ważne dane — etapy 8.1–10.1 zapisują surowy sektor nr 100 pierwszego dysku IDE.
