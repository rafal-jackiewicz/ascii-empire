# --- PLIK: Makefile ---
# "make" buduje obraz płyty z grą, "make run" uruchamia go w QEMU, "make clean" sprząta.

# Narzędzia. Od rozdziału 10.2 jądro jest 64-bitowe i kompilator krzyżowy i686-elf-gcc już go
# nie zbuduje. Używamy zwykłego kompilatora systemowego (na 64-bitowym Linuksie produkuje on kod
# x86-64), a opcjami niżej odbieramy mu wszystko, co zakłada o systemie, dla którego kompiluje.
CC      := gcc
AS      := nasm

# Tryb graficzny, o który jądro poprosi program rozruchowy (nagłówek Multiboot w kernel_entry.asm).
# Zmiana wymaga przebudowania tego pliku: make clean; make GFX_W=800 GFX_H=600 GFX_BPP=16
GFX_W   ?= 1024
GFX_H   ?= 768
GFX_BPP ?= 32
GFXDEFS := -DGFX_W=$(GFX_W) -DGFX_H=$(GFX_H) -DGFX_BPP=$(GFX_BPP)
AR      := ar

# Strażnicy pamięci: "make GUARDS=0" buduje jądro bez kosztownych kontroli sterty
# (po zmianie tej opcji trzeba najpierw wykonać "make clean")
GUARDS  ?= 1

# Dodatkowe opcje kompilatora podawane z wiersza poleceń, np. make EXTRA=-DTAX_ONE_LINE
EXTRA   ?=

# Opcje wspólne dla jądra i programów użytkownika:
#   -m64 -ffreestanding      kod 64-bitowy, bez biblioteki standardowej i bez założeń o systemie
#   -fno-pic -fno-pie        zwykłe adresy bezwzględne (Debian domyślnie buduje programy "przesuwalne")
#   -fno-stack-protector     bez "kanarków" na stosie - wymagają wsparcia, którego nie mamy
#   -fno-asynchronous-unwind-tables   bez tablic do obsługi wyjątków C++
#   -mgeneral-regs-only      ani jednego rozkazu SSE/x87: rejestrów zmiennoprzecinkowych nie zapisujemy
#                            przy przełączaniu wątków, więc nikomu nie wolno ich dotykać
FREESTANDING := -m64 -std=gnu11 -ffreestanding -fno-pic -fno-pie -fno-stack-protector \
                -fno-asynchronous-unwind-tables -mgeneral-regs-only
# Tylko jądro:
#   -mno-red-zone            "czerwona strefa" to 128 bajtów PONIŻEJ wierzchołka stosu, których funkcja
#                            może używać bez przesuwania RSP. Przerwanie odkłada dane właśnie tam.
#   -mcmodel=large           jądro leży pod adresem 0xFFFF8000..., daleko poza zasięgiem 32-bitowych
#                            przesunięć; każdy adres ma więc być pełną liczbą 64-bitową
CFLAGS  := $(FREESTANDING) -mno-red-zone -mcmodel=large -O0 -g -Wall -Wextra -Iinclude -DMEMORY_GUARDS=$(GUARDS) $(EXTRA)
LDFLAGS := -m64 -T linker.ld -ffreestanding -nostdlib -static -no-pie -Wl,--build-id=none -Wl,-z,max-page-size=0x1000

# Lista plików: każdy src/*.c i src/*.asm zamienia się w build/*.o
C_SRC   := $(wildcard src/*.c)
ASM_SRC := $(wildcard src/*.asm)
OBJS    := $(patsubst src/%.c,build/%.o,$(C_SRC)) $(patsubst src/%.asm,build/%.asm.o,$(ASM_SRC))

ISO     := build/ascii-empire.iso

# --- PROGRAMY UŻYTKOWNIKA (katalog user/) ---
# Kompilujemy je osobno i z innymi opcjami: z nagłówków jądra dołączają tylko sysnum.h,
# a Linker układa je od adresu 0x00400000 (skrypt user/user.ld).
USER_CFLAGS   := $(FREESTANDING) -O1 -g -Wall -Wextra -Iuser -Iinclude
USER_PROGRAMS := $(patsubst user/%.c,build/user/%.elf,$(wildcard user/*.c))

# Jeśli moduły GRUB-a dla BIOS-u (pakiet grub-pc-bin) nie są zainstalowane w systemie,
# wskaż katalog z nimi:  make GRUB_DIR=/sciezka/do/usr/lib/grub/i386-pc
GRUB_DIR ?=
GRUB_OPT := $(if $(GRUB_DIR),-d $(GRUB_DIR),)

# Emulator z procesorem 64-bitowym. Na qemu-system-i386 to jądro wypisze jedno zdanie i stanie.
QEMU    := qemu-system-x86_64
# -serial stdio: wszystko, co jądro wyśle na port szeregowy, pojawi się w tym terminalu
# -boot d: startuj z płyty CD (nie z dysku na zapisy)
# Ile pamięci dostaje maszyna wirtualna, np. make run QEMU_MEMORY=6G (puste = domyślne 128 MB)
QEMU_MEMORY ?=
QEMU_FLAGS := -boot d -cdrom $(ISO) -serial stdio $(if $(QEMU_MEMORY),-m $(QEMU_MEMORY),)

.PHONY: run-pendrive run-pendrive-full run-uefi run-uefi-full run-uefi-hello run-net run-lobby1 run-lobby2 all run run-full run-smp run-usb run-sound run-sata run-race debug gdb clean

all: $(ISO) build/hello-esp.img build/esp.img build/pendrive.img build/pendrive-mbr.img build/czytaj-dziennik

# Każdy plik .c kompilujemy osobno. Opcje -MMD -MP każą kompilatorowi zapisać,
# od jakich nagłówków zależy plik - zmiana nagłówka przebuduje właściwe moduły.
build/%.o: src/%.c | build
	$(CC) $(CFLAGS) -MMD -MP -c $< -o $@

build/%.asm.o: src/%.asm | build
	$(AS) -f elf64 $(GFXDEFS) $< -o $@

# Jądro w formacie ELF64. GRUB wczytuje je tak samo jak dotąd (segmenty pod adresy fizyczne)
# i przekazuje sterowanie w trybie 32-bitowym - do trybu długiego przechodzimy sami.
build/kernel.elf: $(OBJS) linker.ld
	$(CC) $(LDFLAGS) -o $@ $(OBJS)
	@grub-file --is-x86-multiboot $@ && echo "kernel.elf: poprawny nagłówek Multiboot" \
	    || (echo "BŁĄD: GRUB nie rozpozna tego jądra (brak nagłówka Multiboot)"; exit 1)

# Obraz płyty: katalog iso/ (z menu GRUB-a) + nasze jądro
$(ISO): build/kernel.elf iso/boot/grub/grub.cfg $(USER_PROGRAMS) user/zepsuty.txt $(wildcard grafika/*.bmp) $(wildcard czcionki/*.psf) $(wildcard dzwieki/*.wav)
	mkdir -p build/iso/boot/grub build/iso/boot/programs
	cp iso/boot/grub/grub.cfg build/iso/boot/grub/
	cp build/kernel.elf build/iso/boot/
	cp $(USER_PROGRAMS) build/iso/boot/programs/
	cp user/zepsuty.txt build/iso/boot/programs/zepsuty.elf
	mkdir -p build/iso/boot/grafika
	cp grafika/*.bmp build/iso/boot/grafika/
	mkdir -p build/iso/boot/czcionki
	cp czcionki/*.psf build/iso/boot/czcionki/
	mkdir -p build/iso/boot/dzwieki
	cp dzwieki/*.wav build/iso/boot/dzwieki/
	grub-mkrescue $(GRUB_OPT) -o $@ build/iso 2>/dev/null

build:
	mkdir -p build

build/user:
	mkdir -p build/user/lib

# Program użytkownika: jego własny plik .c ...
build/user/%.o: user/%.c user/ae.h include/sysnum.h | build/user
	$(CC) $(USER_CFLAGS) -c $< -o $@

# ... plus biblioteka libae.a: wszystkie pliki z user/lib/ spakowane w jedno archiwum.
# Program "ar" to archiwizator - plik .a jest po prostu paczką plików .o.
USER_LIB_OBJS := $(patsubst user/lib/%.c,build/user/lib/%.o,$(wildcard user/lib/*.c))

build/user/lib/%.o: user/lib/%.c user/ae.h include/sysnum.h | build/user
	$(CC) $(USER_CFLAGS) -c $< -o $@

build/user/libae.a: $(USER_LIB_OBJS)
	$(AR) rcs $@ $^

build/user/crt0.o: user/lib/crt0.asm | build/user
	$(AS) -f elf64 $< -o $@

# Łączenie: crt0 (zawsze pierwszy), plik programu i biblioteka. Linker bierze z archiwum
# tylko te pliki .o, których program naprawdę potrzebuje.
build/user/%.elf: build/user/crt0.o build/user/%.o build/user/libae.a user/user.ld
	$(CC) -m64 -T user/user.ld -ffreestanding -nostdlib -static -no-pie -Wl,--build-id=none -Wl,-z,max-page-size=0x1000 -o $@ build/user/crt0.o build/user/$*.o build/user/libae.a

.PRECIOUS: build/user/%.elf build/user/%.o

# Dysk FAT16 gry. Narzędzia mtools pozwalają wkładać pliki do obrazu dysku bez montowania go
# w systemie: mmd zakłada katalog, mcopy kopiuje plik. Do katalogu PROGRAMY trafiają zawodnicy
# Wielkiego Turnieju - pod nazwami w formacie 8.3, bo tylko takie zna nasz FAT16.
# Dwaj ostatni to "czarne owce": program, który sięga pod adres zero, i plik, który nie jest programem.
DISK_PROGRAMS := build/user/ostrozny.elf build/user/agresywny.elf build/user/spirala.elf build/user/bunt_null.elf

magazyn.img: dane/SCENARIO.TXT $(DISK_PROGRAMS) user/zepsuty.txt
	rm -f $@
	mkfs.fat -F 16 -n ASCIIEMPIRE -C $@ 16384
	mmd -i $@ ::ZAPISY ::PROGRAMY
	mcopy -i $@ dane/SCENARIO.TXT ::SCENARIO.TXT
	mcopy -i $@ build/user/ostrozny.elf  ::PROGRAMY/OSTROZNY.ELF
	mcopy -i $@ build/user/agresywny.elf ::PROGRAMY/AGRESYW.ELF
	mcopy -i $@ build/user/spirala.elf   ::PROGRAMY/SPIRALA.ELF
	mcopy -i $@ build/user/bunt_null.elf ::PROGRAMY/BUNT.ELF
	mcopy -i $@ user/zepsuty.txt         ::PROGRAMY/ZEPSUTY.ELF

run: $(ISO)
	$(QEMU) $(QEMU_FLAGS)

# Pełny zestaw urządzeń: dysk, karta sieciowa i dźwięk
run-full: $(ISO) magazyn.img
	$(QEMU) $(QEMU_FLAGS) \
	    -drive file=magazyn.img,format=raw,if=ide \
	    -netdev user,id=n0 -device e1000,netdev=n0 \
	    -audiodev pa,id=snd0 -machine pcspk-audiodev=snd0

# Karta sieciowa e1000 podłączona do "sieci użytkownika" QEMU (nie wymaga uprawnień roota).
# filter-dump zapisuje każdą ramkę, która przeszła przez kartę, do pliku siec.pcap -
# obejrzysz go programem Wireshark albo poleceniem: tcpdump -r siec.pcap -e -n
# hostfwd przekazuje połączenia TCP z portu komputera gospodarza na port gościa: 5007 -> 7 (echo), 5777 -> 7777 (herold), 5500 -> 5000 (Sala Narad)
# Od rozdziału 9.2 także dysk gry (SATA) - pobrane pliki muszą mieć gdzie trafić.
run-net: $(ISO) magazyn.img
	$(QEMU) $(QEMU_FLAGS) \
	    -netdev user,id=n0,hostfwd=tcp:127.0.0.1:5007-:7,hostfwd=tcp:127.0.0.1:5777-:7777,hostfwd=tcp:127.0.0.1:5500-:5000 -device e1000,netdev=n0 \
	    -object filter-dump,id=d0,netdev=n0,file=siec.pcap \
	    -device ahci,id=ahci -drive id=sata0,file=magazyn.img,format=raw,if=none -device ide-hd,drive=sata0,bus=ahci.0

# Dwie gry połączone "kablem" (zwykłym połączeniem TCP między dwoma QEMU). Uruchom w dwóch terminalach:
# najpierw make run-lobby1 (czeka na drugą stronę), potem make run-lobby2. Serwera DHCP w tej sieci
# nie ma, więc po około 30 sekundach obie gry wybiorą sobie adresy 169.254.x.y i zobaczą się w lobby.
run-lobby1: $(ISO)
	$(QEMU) $(QEMU_FLAGS) -netdev socket,id=n0,listen=127.0.0.1:47000 -device e1000,netdev=n0,mac=52:54:00:12:34:56

run-lobby2: $(ISO)
	$(QEMU) $(QEMU_FLAGS) -netdev socket,id=n0,connect=127.0.0.1:47000 -device e1000,netdev=n0,mac=52:54:00:12:34:57

# Dysk gry na kontrolerze AHCI (SATA) zamiast na starym złączu IDE.
# -device ahci dokłada kontroler, -device ide-hd,bus=ahci.0 podłącza dysk do jego pierwszego portu.
# Cztery procesory (rdzenie): -smp 4
run-smp: $(ISO) magazyn.img
	$(QEMU) $(QEMU_FLAGS) -smp 4 \
	    -device ahci,id=ahci \
	    -drive id=sata0,file=magazyn.img,format=raw,if=none -device ide-hd,drive=sata0,bus=ahci.0

# Kontroler USB (xHCI) z klawiaturą i myszą. Urządzenia PS/2 zostają - QEMU ma je zawsze.
# id=xhci nadaje kontrolerowi nazwę, bus=xhci.0 wtyka urządzenie w jego magistralę.
run-usb: $(ISO) magazyn.img
	$(QEMU) $(QEMU_FLAGS) -smp 4 \
	    -device ahci,id=ahci \
	    -drive id=sata0,file=magazyn.img,format=raw,if=none -device ide-hd,drive=sata0,bus=ahci.0 \
	    -device qemu-xhci,id=xhci -device usb-kbd,bus=xhci.0 -device usb-mouse,bus=xhci.0

run-sata: $(ISO) magazyn.img
	$(QEMU) $(QEMU_FLAGS) \
	    -device ahci,id=ahci \
	    -drive id=sata0,file=magazyn.img,format=raw,if=none -device ide-hd,drive=sata0,bus=ahci.0

# Wyścig Magazynierów: dwa dyski naraz - stary (IDE) i nowy (SATA). Gra używa nowego; klawisz F6 mierzy oba.
stary.img:
	mkfs.fat -F 16 -n STARY -C $@ 16384

run-race: $(ISO) magazyn.img stary.img
	$(QEMU) $(QEMU_FLAGS) \
	    -drive file=stary.img,format=raw,if=ide \
	    -device ahci,id=ahci \
	    -drive id=sata0,file=magazyn.img,format=raw,if=none -device ide-hd,drive=sata0,bus=ahci.0

# Karta dźwiękowa AC'97. Dźwięk trafia do pliku dzwiek.wav (zamiast do głośników) - łatwo go potem
# odsłuchać albo zmierzyć. Kto woli słyszeć na żywo: zamienić "wav,id=snd0,path=dzwiek.wav" na "pa,id=snd0".
run-sound: $(ISO) magazyn.img
	$(QEMU) $(QEMU_FLAGS) -smp 4 \
	    -device ahci,id=ahci \
	    -drive id=sata0,file=magazyn.img,format=raw,if=none -device ide-hd,drive=sata0,bus=ahci.0 \
	    -audiodev wav,id=snd0,path=dzwiek.wav -device AC97,audiodev=snd0

# --- DEBUGOWANIE ---
# Terminal 1: "make debug" uruchamia QEMU zamrożone na pierwszej instrukcji (-S)
#             i każe mu czekać na debugger pod portem 1234 (-s).
debug: $(ISO)
	$(QEMU) $(QEMU_FLAGS) -s -S

# Terminal 2: "make gdb" podłącza GDB do zamrożonej maszyny.
#             Nazwy funkcji i numery linii GDB bierze z pliku kernel.elf.
gdb: build/kernel.elf
	gdb -q build/kernel.elf \
	    -ex "set architecture i386" \
	    -ex "target remote localhost:1234"

# =====================================================================
# UEFI (rozdział 11)
# Program UEFI to plik w formacie PE32+ - takim samym jak programy Windows. Budujemy go kompilatorem
# MinGW (pakiet gcc-mingw-w64-x86-64), który ten format zna i stosuje umowę wywołań Microsoftu.
#   -Wl,--subsystem,10    pole "rodzaj programu" w nagłówku PE: 10 = program UEFI
#   -Wl,-e,efi_main       pierwsza funkcja programu
# =====================================================================
EFI_CC     := x86_64-w64-mingw32-gcc
EFI_CFLAGS := -std=gnu11 -ffreestanding -fno-stack-protector -mno-red-zone -mgeneral-regs-only -mno-stack-arg-probe \
              -O1 -Wall -Wextra -Iuefi
#   -pie                  program "przenośny": firmware może go wczytać pod DOWOLNY adres.
#                         Bez tej opcji konsolidator wpisuje do nagłówka uwagę "relokacje usunięte"
#                         i sztywny adres 4 MB. OVMF ma tam wolną pamięć, więc program działał;
#                         na komputerze, który ma ją zajętą, firmware nie mogłoby go wczytać.
EFI_LDFLAGS := -nostdlib -pie -Wl,--subsystem,10 -Wl,-e,efi_main
# Oprogramowanie układowe UEFI dla QEMU (pakiet ovmf)
OVMF ?= /usr/share/ovmf/OVMF.fd

build/uefi:
	mkdir -p build/uefi

build/uefi/%.o: uefi/%.c uefi/efi.h uefi/efilib.h | build/uefi
	$(EFI_CC) $(EFI_CFLAGS) -c $< -o $@

build/uefi/hello.efi: build/uefi/hello.o build/uefi/efilib.o
	$(EFI_CC) $(EFI_LDFLAGS) -o $@ $^

# Obraz dysku z partycją ESP w skrócie: system plików FAT, a w nim plik \EFI\BOOT\BOOTX64.EFI.
# Tej nazwy firmware szuka samo, gdy nikt mu nie powiedział, co uruchomić.
build/hello-esp.img: build/uefi/hello.efi
	rm -f $@
	mformat -C -i $@ -F -T 131072 -v UEFI ::
	mmd -i $@ ::/EFI ::/EFI/BOOT
	mcopy -i $@ build/uefi/hello.efi ::/EFI/BOOT/BOOTX64.EFI

# PROGRAM ŁADUJĄCY (rozdział 11.2) i dysk startowy UEFI z całą grą.
build/uefi/loader.efi: build/uefi/loader.o build/uefi/efilib.o
	$(EFI_CC) $(EFI_LDFLAGS) -o $@ $^

build/uefi/loader.o: include/boot.h

# Plik ustawień programu ładującego powstaje z menu GRUB-a: te same moduły, w tej samej kolejności.
# Z linii "module /boot/programs/wedrowiec.elf wedrowiec" robimy "modul wedrowiec.elf wedrowiec".
UEFI_MODE ?= $(GFX_W)x$(GFX_H)
UEFI_WAIT ?= 3
# Są dwa takie pliki: build/rozruch.txt dla maszyny wirtualnej (uefi/rozruch-poczatek.txt) oraz
# build/rozruch-pendrive.txt dla prawdziwego komputera (uefi/rozruch-pendrive.txt) - z innym menu.
build/rozruch%.txt: uefi/rozruch%.txt iso/boot/grub/grub.cfg | build
	@sed -e 's/@TRYB@/$(UEFI_MODE)/' -e 's/@CZEKAJ@/$(UEFI_WAIT)/' $< > $@
	@awk '/^menuentry/ { n++ } n == 1 && $$1 == "module" { k = split($$2, part, "/"); print "modul", part[k], $$3 }' iso/boot/grub/grub.cfg >> $@
# Trzeci plik (rozdział 13.1): to samo menu co w rozruch-pendrive.txt, ale z trybem "najwiekszy" -
# program ładujący bierze największy tryb, jaki obsługuje jądro (na laptopie: własny tryb ekranu).
# Trafia do obrazu z tablicą MBR, czyli tego, który nagrywamy na prawdziwą pamięć USB.
# Od rozdziału 13.5 z tego pliku znika pozycja "Z dyskiem SATA": laptop z rozdziału 12.6 ma w kontrolerze
# SATA dysk z danymi właściciela, a nasz sterownik SATA umie zapisywać. Czego nie ma w menu, tego nie
# wybierze się przez pomyłkę.
build/rozruch-sprzet.txt: uefi/rozruch-pendrive.txt iso/boot/grub/grub.cfg | build
	@sed -e 's/@TRYB@/najwiekszy/' -e 's/@CZEKAJ@/$(UEFI_WAIT)/' -e '/TYLKO w maszynie wirtualnej/d' $< > $@
	@awk '/^menuentry/ { n++ } n == 1 && $$1 == "module" { k = split($$2, part, "/"); print "modul", part[k], $$3 }' iso/boot/grub/grub.cfg >> $@
build/rozruch.txt: uefi/rozruch-poczatek.txt iso/boot/grub/grub.cfg | build
	@sed -e 's/@TRYB@/$(UEFI_MODE)/' -e 's/@CZEKAJ@/$(UEFI_WAIT)/' $< > $@
	@awk '/^menuentry/ { n++ } n == 1 && $$1 == "module" { k = split($$2, part, "/"); print "modul", part[k], $$3 }' iso/boot/grub/grub.cfg >> $@

# Dysk: system plików FAT z programem ładującym pod nazwą, której szuka firmware,
# oraz katalogiem \ae z jądrem, ustawieniami i wszystkimi modułami.
# ESP_FILES wypełnia system plików wskazany w $(1) - ten sam przepis dla obu obrazów niżej;
# $(2) to plik ustawień, który na dysku zawsze nazywa się rozruch.txt.
define ESP_FILES
	mmd -i $(1) ::/EFI ::/EFI/BOOT ::/ae
	mcopy -i $(1) build/uefi/loader.efi ::/EFI/BOOT/BOOTX64.EFI
	mcopy -i $(1) build/kernel.elf ::/ae/
	mcopy -i $(1) $(2) ::/ae/rozruch.txt
	mcopy -i $(1) build/iso/boot/programs/* build/iso/boot/grafika/* build/iso/boot/czcionki/* build/iso/boot/dzwieki/* ::/ae/
endef

build/esp.img: build/uefi/loader.efi build/rozruch.txt $(ISO)
	rm -f $@
	mformat -C -i $@ -F -T 131072 -v ASCIIEMPIRE ::
	$(call ESP_FILES,$@,build/rozruch.txt)

# =====================================================================
# DYSK STARTOWY Z PRAWDZIWEGO ZDARZENIA (rozdział 12.1)
# build/esp.img to "goły" system plików, bez tablicy partycji. Obraz dla pamięci USB ma tablicę
# partycji GPT, a system plików FAT32 leży w partycji typu "EFI System" (ESP) od 1 MB.
# Tablicę zapisuje nasz program narzedzia/mkgpt.c - zwykły program Linuksa, stąd HOST_CC.
# =====================================================================
HOST_CC    ?= gcc
USB_MB     ?= 64

build/mkgpt: narzedzia/mkgpt.c | build
	$(HOST_CC) -std=gnu11 -O2 -Wall -Wextra -o $@ $<

# mkgpt tworzy plik od nowa i wypisuje długość partycji w sektorach; partycja zaczyna się
# zawsze od 1 MB (sektor 2048). Zapis "plik@@1M" mówi narzędziom mtools: system plików zaczyna
# się 1 MB od początku pliku.
#   -F        FAT32 (tego oczekuje specyfikacja UEFI od partycji ESP na dysku)
#   -T        liczba sektorów systemu plików = długość partycji
#   -H        "sektory ukryte": ile sektorów dysku poprzedza partycję (pole w nagłówku FAT)
build/pendrive.img: build/mkgpt build/uefi/loader.efi build/rozruch-pendrive.txt $(ISO)
	build/mkgpt $@ $(USB_MB) > build/pendrive.sektory
	mformat -i $@@@1M -F -T $$(cat build/pendrive.sektory) -H 2048 -v ASCIIEMPIRE ::
	$(call ESP_FILES,$@@@1M,build/rozruch-pendrive.txt)

# TA SAMA PAMIĘĆ Z TABLICĄ MBR (rozdział 12.6)
# Komputer testowy nie pokazał w menu startu pamięci z tablicą GPT, a tę samą partycję pod
# klasyczną tablicą MBR pokazał i uruchomił. Ten obraz różni się od pendrive.img przede wszystkim
# pierwszym megabajtem (partycja jest też o megabajt dłuższa, bo MBR nie ma kopii zapasowej na końcu):
# tablicę zapisuje narzedzia/mkmbr.c, a w pierwszym sektorze siedzi
# kod z narzedzia/legacy.asm - komunikat dla komputera, który wystartuje pamięć w trybie BIOS.
build/mkmbr: narzedzia/mkmbr.c | build
	$(HOST_CC) -std=gnu11 -O2 -Wall -Wextra -o $@ $<

# Czytnik dziennika zapisanego na pamięci USB (rozdział 13.2): build/czytaj-dziennik obraz-albo-kopia
build/czytaj-dziennik: narzedzia/czytaj-dziennik.c | build
	$(HOST_CC) -std=gnu11 -O2 -Wall -Wextra -o $@ $<

build/legacy.bin: narzedzia/legacy.asm | build
	nasm -f bin $< -o $@

build/pendrive-mbr.img: build/mkmbr build/legacy.bin build/uefi/loader.efi build/rozruch-sprzet.txt $(ISO)
	build/mkmbr $@ $(USB_MB) build/legacy.bin > build/pendrive-mbr.sektory
	mformat -i $@@@1M -F -T $$(cat build/pendrive-mbr.sektory) -H 2048 -v ASCIIEMPIRE ::
	$(call ESP_FILES,$@@@1M,build/rozruch-sprzet.txt)

# Obraz z tablicą MBR w QEMU jako pamięć USB (firmware OVMF, kontroler xHCI)
run-pendrive-mbr: build/pendrive-mbr.img
	$(QEMU) $(subst build/pendrive.img,build/pendrive-mbr.img,$(PENDRIVE_FLAGS)) -net none

# Start z UEFI: zamiast płyty z GRUB-em podajemy firmware OVMF i nasz dysk
UEFI_FLAGS := -bios $(OVMF) -drive format=raw,file=build/esp.img -serial stdio $(if $(QEMU_MEMORY),-m $(QEMU_MEMORY),)
run-uefi: build/esp.img
	$(QEMU) $(UEFI_FLAGS)

# To samo co run-smp plus karta sieciowa, ale przez UEFI: cztery procesory, dysk SATA z grą i karta sieciowa
run-uefi-full: build/esp.img magazyn.img
	$(QEMU) $(UEFI_FLAGS) -smp 4 \
	    -device ahci,id=ahci \
	    -drive id=sata0,file=magazyn.img,format=raw,if=none -device ide-hd,drive=sata0,bus=ahci.0 \
	    -netdev user,id=n0 -device e1000,netdev=n0

run-uefi-hello: build/hello-esp.img
	$(QEMU) -bios $(OVMF) -drive format=raw,file=build/hello-esp.img -serial stdio -net none

clean:
	rm -rf build

# Dołączamy wygenerowane listy zależności (jeśli już istnieją)
-include $(OBJS:.o=.d)

# Obraz pamięci USB uruchomiony w QEMU tak, jak zobaczy go prawdziwy komputer: jako pamięć USB
# podłączona do kontrolera xHCI. Dysków poza nią nie ma.
PENDRIVE_FLAGS := -bios $(OVMF) -serial stdio $(if $(QEMU_MEMORY),-m $(QEMU_MEMORY),) \
	    -device qemu-xhci,id=xhci \
	    -drive if=none,id=pendrive,format=raw,file=build/pendrive.img -device usb-storage,bus=xhci.0,drive=pendrive
run-pendrive: build/pendrive.img
	$(QEMU) $(PENDRIVE_FLAGS) -net none

# To samo, ale w komputerze "z wyposażeniem": cztery procesory, klawiatura i mysz USB,
# dysk SATA z grą i karta sieciowa
run-pendrive-full: build/pendrive.img magazyn.img
	$(QEMU) $(PENDRIVE_FLAGS) -smp 4 \
	    -device usb-kbd,bus=xhci.0 -device usb-mouse,bus=xhci.0 \
	    -device ahci,id=ahci \
	    -drive id=sata0,file=magazyn.img,format=raw,if=none -device ide-hd,drive=sata0,bus=ahci.0 \
	    -netdev user,id=n0 -device e1000,netdev=n0
