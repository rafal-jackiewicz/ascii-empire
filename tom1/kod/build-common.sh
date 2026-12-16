#!/bin/bash
# Wspolny skrypt budujacy: uruchamiaj z katalogu etapu, np.  cd tom1/kod/3.2 && ../build-common.sh
set -e
nasm -f bin boot.asm -o boot.bin
nasm -f elf32 kernel_entry.asm -o kernel_entry.o
OBJS="kernel_entry.o"
if [ -f interrupts.asm ]; then nasm -f elf32 interrupts.asm -o interrupts.o; OBJS="$OBJS interrupts.o"; fi
gcc -m32 -ffreestanding -fno-pie -fno-stack-protector -c kernel.c -o kernel.o
ld -m elf_i386 -o kernel.bin -Ttext 0x10000 $OBJS kernel.o --oformat binary
cat boot.bin kernel.bin > ascii-empire.img
truncate -s 1440k ascii-empire.img
ls -l kernel.bin
