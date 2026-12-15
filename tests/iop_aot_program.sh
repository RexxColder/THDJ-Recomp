#!/usr/bin/env bash
# Rebuilds tests/iop_aot_program.bin from tests/iop_aot_program.s.
# Only clang (its MIPS backend) and lld are needed; the program is our own test code, not a game.
# The binary is committed so a build of the tree does not need the MIPS assembler.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
clang --target=mipsel-unknown-elf -march=mips1 -mabi=32 -nostdlib -c "$here/iop_aot_program.s" -o "$tmp/program.o"
ld.lld -m elf32ltsmip -Ttext=0x20000 -e _start -o "$tmp/program.elf" "$tmp/program.o"
llvm-objcopy -O binary --only-section=.text "$tmp/program.elf" "$here/iop_aot_program.bin"
printf 'wrote %s: %s bytes\n' "$here/iop_aot_program.bin" "$(stat -c %s "$here/iop_aot_program.bin")"
