# --- PLIK: Makefile ---
# "make" buduje obraz płyty z grą, "make run" uruchamia go w QEMU, "make clean" sprząta.

# Narzędzia: nasz kompilator krzyżowy (patrz rozdział 1.2)
CC      := i686-elf-gcc
OBJCOPY := i686-elf-objcopy
AS      := nasm

# Tryb graficzny, o który jądro poprosi program rozruchowy (nagłówek Multiboot w kernel_entry.asm).
# Zmiana wymaga przebudowania tego pliku: make clean; make GFX_W=800 GFX_H=600 GFX_BPP=16
GFX_W   ?= 1024
GFX_H   ?= 768
GFX_BPP ?= 32
GFXDEFS := -DGFX_W=$(GFX_W) -DGFX_H=$(GFX_H) -DGFX_BPP=$(GFX_BPP)
AR      := i686-elf-ar

# Strażnicy pamięci: "make GUARDS=0" buduje jądro bez kosztownych kontroli sterty
# (po zmianie tej opcji trzeba najpierw wykonać "make clean")
GUARDS  ?= 1

# Dodatkowe opcje kompilatora podawane z wiersza poleceń, np. make EXTRA=-DTAX_ONE_LINE
EXTRA   ?=

CFLAGS  := -std=gnu11 -ffreestanding -O0 -g -Wall -Wextra -Iinclude -DMEMORY_GUARDS=$(GUARDS) $(EXTRA)
LDFLAGS := -T linker.ld -ffreestanding -nostdlib
LIBGCC  := -lgcc

# Lista plików: każdy src/*.c i src/*.asm zamienia się w build/*.o
C_SRC   := $(wildcard src/*.c)
ASM_SRC := $(wildcard src/*.asm)
OBJS    := $(patsubst src/%.c,build/%.o,$(C_SRC)) $(patsubst src/%.asm,build/%.asm.o,$(ASM_SRC))

ISO     := build/ascii-empire.iso

# --- PROGRAMY UŻYTKOWNIKA (katalog user/) ---
# Kompilujemy je osobno i z innymi opcjami: z nagłówków jądra dołączają tylko sysnum.h,
# a Linker układa je od adresu 0x00400000 (skrypt user/user.ld).
USER_CFLAGS   := -std=gnu11 -ffreestanding -O1 -g -Wall -Wextra -Iuser -Iinclude
USER_PROGRAMS := $(patsubst user/%.c,build/user/%.elf,$(wildcard user/*.c))

# Jeśli moduły GRUB-a dla BIOS-u (pakiet grub-pc-bin) nie są zainstalowane w systemie,
# wskaż katalog z nimi:  make GRUB_DIR=/sciezka/do/usr/lib/grub/i386-pc
GRUB_DIR ?=
GRUB_OPT := $(if $(GRUB_DIR),-d $(GRUB_DIR),)

# Od rozdziału 10: emulator z procesorem 64-bitowym. Nasze 32-bitowe jądro działa na nim bez zmian -
# każdy procesor x86-64 startuje w trybie zgodnym z 32-bitowym.
QEMU    := qemu-system-x86_64
# -serial stdio: wszystko, co jądro wyśle na port szeregowy, pojawi się w tym terminalu
# -boot d: startuj z płyty CD (nie z dysku na zapisy)
QEMU_FLAGS := -boot d -cdrom $(ISO) -serial stdio

.PHONY: check64 run-net run-lobby1 run-lobby2 all run run-full run-smp run-usb run-sound run-sata run-race debug gdb clean

all: $(ISO)

# Każdy plik .c kompilujemy osobno. Opcje -MMD -MP każą kompilatorowi zapisać,
# od jakich nagłówków zależy plik - zmiana nagłówka przebuduje właściwe moduły.
build/%.o: src/%.c | build
	$(CC) $(CFLAGS) -MMD -MP -c $< -o $@

build/%.asm.o: src/%.asm | build
	$(AS) -f elf32 $(GFXDEFS) $< -o $@

# Jądro w formacie ELF. GRUB potrafi wczytać taki plik bezpośrednio,
# więc znika zarówno "goła" postać binarna, jak i limit 32 KB.
build/kernel.elf: $(OBJS) linker.ld
	$(CC) $(LDFLAGS) -o $@ $(OBJS) $(LIBGCC)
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
	$(AS) -f elf32 $< -o $@

# Łączenie: crt0 (zawsze pierwszy), plik programu i biblioteka. Linker bierze z archiwum
# tylko te pliki .o, których program naprawdę potrzebuje.
build/user/%.elf: build/user/crt0.o build/user/%.o build/user/libae.a user/user.ld
	$(CC) -T user/user.ld -ffreestanding -nostdlib -o $@ build/user/crt0.o build/user/$*.o build/user/libae.a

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

clean:
	rm -rf build

# Dołączamy wygenerowane listy zależności (jeśli już istnieją)
-include $(OBJS:.o=.d)

# Sprawdzian przed przeprowadzką: kompilujemy każdy plik C tak, jak dla procesora 64-bitowego
# (kompilatorem systemowym, bez łączenia), i liczymy komunikaty. Pliki z listy ARCH_FILES są z natury
# 32-bitowe - zastąpi je rozdział 10.2 - więc ich nie liczymy.
ARCH_FILES := src/vmm.c src/gdt.c src/idt.c src/task.c src/syscall.c src/panic.c src/smp.c src/process.c src/elf.c
CC64 ?= gcc
check64:
	@mkdir -p build
	@python3 check64.py "$(CC64)" "$(GUARDS)" $(filter-out $(ARCH_FILES),$(C_SRC))
