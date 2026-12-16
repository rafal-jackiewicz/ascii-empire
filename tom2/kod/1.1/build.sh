#!/bin/bash
# Budowanie etapu 1.1 "po staremu" - ostatni raz wpisujemy to wszystko ręcznie!
set -e
nasm -f bin boot.asm -o boot.bin
nasm -f elf32 kernel_entry.asm -o kernel_entry.o
nasm -f elf32 interrupts.asm -o interrupts.o
OBJS=""
for f in src/*.c; do
    o="${f%.c}.o"
    gcc -m32 -ffreestanding -fno-pie -fno-stack-protector -Iinclude -c "$f" -o "$o"
    OBJS="$OBJS $o"
done
ld -m elf_i386 -o kernel.bin -Ttext 0x10000 kernel_entry.o interrupts.o $OBJS --oformat binary
cat boot.bin kernel.bin > ascii-empire.img
truncate -s 1440k ascii-empire.img
ls -l kernel.bin
