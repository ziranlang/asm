#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d "${TMPDIR:-/tmp}/ziran-asm.XXXXXXXX")
trap 'rm -rf "$tmp"' EXIT
cc=${CC:-cc}
set -- -std=c99 -Wall -Wextra -Werror -pedantic
for name in symbol_index encoding expand nasm_expand x87 evex half vex_extra system x87_extra legacy_vector evex_extra amx mpx special hints knc implicit; do
  "$cc" "$@" "tests/$name.c" -o "$tmp/$name"
  "$tmp/$name"
done
for name in nasm_lower ir_flow xop mvex seh branch vector_alternates; do
  "$cc" "$@" "tests/$name.c" ziran_asm.c ../elf/ziran_elf.c -lm -o "$tmp/$name"
  "$tmp/$name"
done
"$cc" "$@" tests/assemble.c ziran_asm.c ../elf/ziran_elf.c -lm -o "$tmp/assemble"
"$tmp/assemble" "$tmp/example.o"
readelf -wf "$tmp/example.o" | grep -q 'DW_CFA_offset: r3 (rbx) at cfa-16'
readelf -rW "$tmp/example.o" | grep -q 'R_X86_64_PLT32 .* increment - 4'
"$cc" "$@" tests/link.c "$tmp/example.o" -o "$tmp/link"
"$tmp/link"
