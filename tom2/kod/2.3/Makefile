# --- PLIK: Makefile ---
# "make" buduje obraz gry, "make run" uruchamia go w QEMU, "make clean" sprząta.

# Narzędzia: nasz kompilator krzyżowy (patrz rozdział 1.2)
CC      := i686-elf-gcc
OBJCOPY := i686-elf-objcopy
AS      := nasm

CFLAGS  := -std=gnu11 -ffreestanding -O0 -g -Wall -Wextra -Iinclude
LDFLAGS := -T linker.ld -ffreestanding -nostdlib
LIBGCC  := -lgcc

# Lista plików: każdy src/*.c i src/*.asm zamienia się w build/*.o
C_SRC   := $(wildcard src/*.c)
ASM_SRC := $(wildcard src/*.asm)
OBJS    := $(patsubst src/%.c,build/%.o,$(C_SRC)) $(patsubst src/%.asm,build/%.asm.o,$(ASM_SRC))

IMAGE   := build/ascii-empire.img
# Bootloader wczytuje 64 sektory = 32768 bajtów. Większe jądro by się nie zmieściło.
MAX_KERNEL := 32768

QEMU    := qemu-system-i386
# -serial stdio: wszystko, co jądro wyśle na port szeregowy, pojawi się w tym terminalu
QEMU_FLAGS := -boot a -drive file=$(IMAGE),format=raw,if=floppy -serial stdio

.PHONY: all run run-full debug gdb clean

all: $(IMAGE)

# Każdy plik .c kompilujemy osobno. Opcje -MMD -MP każą kompilatorowi zapisać,
# od jakich nagłówków zależy plik - zmiana nagłówka przebuduje właściwe moduły.
build/%.o: src/%.c | build
	$(CC) $(CFLAGS) -MMD -MP -c $< -o $@

build/%.asm.o: src/%.asm | build
	$(AS) -f elf32 $< -o $@

build/boot.bin: boot/boot.asm | build
	$(AS) -f bin $< -o $@

# Jądro w formacie ELF (z nazwami funkcji i informacjami dla debuggera)...
build/kernel.elf: $(OBJS) linker.ld
	$(CC) $(LDFLAGS) -o $@ $(OBJS) $(LIBGCC)

# ...oraz jego "goła" postać binarna, którą potrafi wczytać nasz bootloader
build/kernel.bin: build/kernel.elf
	$(OBJCOPY) -O binary $< $@
	@size=$$(stat -c %s $@); \
	if [ $$size -gt $(MAX_KERNEL) ]; then \
	    echo "BŁĄD: kernel.bin ma $$size bajtów, a bootloader wczytuje tylko $(MAX_KERNEL)!"; exit 1; \
	else echo "kernel.bin: $$size z $(MAX_KERNEL) bajtów"; fi

$(IMAGE): build/boot.bin build/kernel.bin
	cat build/boot.bin build/kernel.bin > $@
	truncate -s 1440k $@

build:
	mkdir -p build

# Dysk FAT16 na zapisy gry (tworzony tylko raz)
magazyn.img:
	mkfs.fat -F 16 -n ASCIIEMPIRE -C $@ 16384

run: $(IMAGE)
	$(QEMU) $(QEMU_FLAGS)

# Pełny zestaw urządzeń: dysk, karta sieciowa i dźwięk
run-full: $(IMAGE) magazyn.img
	$(QEMU) $(QEMU_FLAGS) \
	    -drive file=magazyn.img,format=raw,if=ide \
	    -netdev user,id=n0 -device pcnet,netdev=n0 \
	    -audiodev pa,id=snd0 -machine pcspk-audiodev=snd0

# --- DEBUGOWANIE ---
# Terminal 1: "make debug" uruchamia QEMU zamrożone na pierwszej instrukcji (-S)
#             i każe mu czekać na debugger pod portem 1234 (-s).
debug: $(IMAGE)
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
