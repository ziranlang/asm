#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d "${TMPDIR:-/tmp}/asm-coff.XXXXXXXX")
trap 'rm -rf "$tmp"' EXIT
export LC_ALL=C
"${CC:-cc}" -std=c99 -Wall -Wextra -Werror -pedantic tests/coff.c -o "$tmp/test"
cd "$tmp"
./test main.o external.o
dump=x86_64-w64-mingw32-objdump
"$dump" -h -t -r -s main.o > object
x86_64-w64-mingw32-ld --image-base 0x400000 -e entry_point_long -o linked.exe main.o external.o
"$dump" -s -j .text -j .data -j .pdata -j .xdata linked.exe > linked
grep -Fq 'file format pe-x86-64' object
grep -Fq '.rdata$long_section' object
awk '
  $2 == ".text" && $NF == "2**4" { getline; code = /READONLY, CODE$/ }
  $2 == ".data" && $NF == "2**3" { getline; data = /RELOC, DATA$/ }
  $2 == ".pdata" { getline; pdata = /RELOC, READONLY, DATA$/ }
  $2 == ".xdata" { getline; xdata = /LOAD, READONLY, DATA$/ }
  $2 == ".bss" && $3 == "00000020" && $NF == "2**5" { getline; bss = ($1 == "ALLOC" && NF == 1) }
  END { exit !(code && data && pdata && xdata && bss) }
' object
for pair in 'REL32 external_function' 'REL32 entry_point_long' \
            'ADDR64 entry_point_long' 'ADDR32 entry_point_long' \
            'ADDR32NB entry_point_long' 'ADDR32NB unwind01'; do
  grep -Eq "IMAGE_REL_AMD64_${pair% *}[[:space:]]+${pair#* }$" object
done
test "$(grep -Ec 'IMAGE_REL_AMD64_ADDR32NB[[:space:]]+entry_point_long$' object)" -eq 2
grep -Fq 'e8000000 00c3feff ffff' object
grep -Fq 'ffffffff ffffffff 03000000' object
# With image base 0x400000, .text starts at RVA 0x1000 and .xdata at 0x5000.
# Check both relative displacements, both absolute addresses and all three RVAs.
grep -Fq '401000 e80b0000 00c3f4ff ffff' linked
grep -Fq '402000 ff0f4000 00000000 03104000' linked
grep -Fq '404000 00100000 06100000 00500000' linked
grep -Fq '405000 01000000' linked
