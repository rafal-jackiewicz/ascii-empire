# ASCII Empire — kod źródłowy

To repozytorium zawiera kompletny kod źródłowy i wszystkie listingi z serii książek **„ASCII Empire”**, której autorem jest **Rafał Jackiewicz**. Książki pokazują krok po kroku, jak napisać od zera — w C i asemblerze x86 — system operacyjny, który od pierwszego rozdziału jest grą strategiczną.

## Książki

| Tom | Tytuł | Podtytuł | ISBN |
|---|---|---|---|
| 1 | ASCII Empire, Tom 1: Kod Imperium | Napisz własny system operacyjny, który jest grą | 9798152901665 |
| 2 | ASCII Empire, Tom 2: Epoka Wielu Władców | Od gry do prawdziwego systemu operacyjnego | 9798152920734 |
| 3 | ASCII Empire, Tom 3: Imperium bez Granic | Wiele procesorów, okna, dźwięk i sieć |9798154705032 |
| 4 | ASCII Empire, Tom 4: Na Otwartym Oceanie | Od emulatora do prawdziwego komputera |9798155167945 |

Kod jest uzupełnieniem książek: to w nich jest wyjaśnione, co każdy plik robi i dlaczego wygląda właśnie tak.

## Co jest w repozytorium

Każdy katalog `N.M` to **punkt kontrolny**: pełny, działający stan projektu po podrozdziale N.M. Jeśli zgubisz się przy przepisywaniu fragmentów z książki, porównaj swój plik z gotowym.

| Książka | Katalog | Punkty kontrolne |
|---|---|---|
| Tom 1: Kod Imperium | `tom1/kod/` | 1.2 – 10.2 |
| Tom 2: Epoka Wielu Władców | `tom2/kod/` | 1.1 – 12.3 |
| Tom 3: Imperium bez Granic | `tom3/kod/` | 0.0 – 9.3 |
| Tom 4: Na Otwartym Oceanie | `tom3/kod/` | 10.1 – 13.10 |

Tom 3 i tom 4 powstały jako jedna całość z ciągłą numeracją rozdziałów, dlatego kod obu leży w `tom3/kod/` — tak też wskazują go obie książki. Tom 1 nazywa swój katalog po prostu `kod/`; tutaj jest to `tom1/kod/`.

Każdy tom zaczyna od kodu, na którym skończył poprzedni: `tom2/kod/1.1` wychodzi od `tom1/kod/10.2`, a `tom3/kod/0.0` to kopia `tom2/kod/12.3`.

## Budowanie i uruchamianie

Potrzebne narzędzia i ich instalację opisuje początek każdego tomu. W skrócie (Debian i pochodne):

* **Tom 1** — `nasm`, `gcc`, `qemu-system-x86`. W katalogu etapu (od 2.2):

      cd tom1/kod/10.2 && ../build-common.sh
      qemu-system-i386 -boot a -drive file=ascii-empire.img,format=raw,if=floppy

  Szczegóły i etapy 1.2–2.1: `tom1/kod/README.md`.

* **Tomy 2–4** — kompilator krzyżowy `i686-elf-gcc` (jego budowę opisuje rozdział 1.2 tomu 2), a od rozdziału 3.1 tomu 2 także `grub-common grub-pc-bin xorriso`; od rozdziału 11.2 `mtools dosfstools`. W katalogu etapu:

      cd tom2/kod/12.3 && make && make run

  Dalsze cele `make` (np. `make debug`, `make gdb`) oraz dodatkowe pakiety potrzebne w tomie 4 opisują odpowiednie rozdziały.

Kod sprawdzano na Debianie 11 z QEMU 5.2.0, GCC 10.2, NASM 2.15.05, GNU Make 4.3 i GRUB 2.06. Pliki powstające przy budowaniu (obrazy dysków, pliki `.o`, katalogi `build/`) nie są częścią repozytorium.

## Ostrożnie z prawdziwym sprzętem

Tomy 1–3 działają wyłącznie w emulatorze. Kod z rozdziałów 12 i 13 tomu 4 uruchamia się na fizycznym komputerze i zawiera sterowniki dysków. Zanim uruchomisz go poza emulatorem, przeczytaj w książce rozdziały o bezpieczeństwie — robisz to na własną odpowiedzialność.

System nie ma zapory ani szyfrowania; kodu sieciowego używaj tylko we własnej sieci domowej.

## Licencja

Copyright 2026 Rafał Jackiewicz. Kod jest udostępniony na licencji [Apache License 2.0](LICENSE).

Wyjątek: czcionka Terminus Font (autor: Dimitar Toshkov Zhekov) na licencji SIL Open Font License 1.1 — szczegóły w pliku [NOTICE](NOTICE).
