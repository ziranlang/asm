"""Differential scalar probes using the full-width ARM64 observation fixture."""
from pathlib import Path
import runpy
import tempfile

from portable import COMPILER, run

fixture = runpy.run_path(str(Path(__file__).with_name('arm64-conditions.py')))
Program, signed = fixture['Program'], fixture['signed']
A, B = 0x81ABCDEF923456D9, 0xF0103289ABCDEF17
MASK = (1 << 64) - 1


def shifts(bits):
    p = Program()
    r = 'W' if bits == 32 else 'X'
    mask = (1 << bits) - 1
    a = A & mask
    for count in (0, 1, bits-1, bits, bits+1, MASK):
        k = count % bits
        for op, result in [('LSL', a << k), ('lsr', a >> k), ('AsR', signed(a, bits) >> k),
                           ('ROR', (a >> k) | (a << (bits-k)))]:
            p.case(f'{op}V {r}0,{r}2,{r}3', A, count, 11, result & mask, 11)
            if count >= bits:
                p.case(f'{op} {r}3,{r}2,{r}3; mov x0,x3', A, count, 5, result & mask, 5)
    return p


def fields(bits):
    p = Program()
    p.lines += ['.equ WIDTH,2+3*2', '.equ TOP,(' + str(bits) + '-WIDTH)']
    r = 'W' if bits == 32 else 'X'
    mask = (1 << bits) - 1
    a, b = A & mask, B & mask
    top = a >> (bits-8)
    for op, result in [('UBFX', top), ('SbFx', signed(top, 8))]:
        p.case(f'{op} {r}0,{r}2,#TOP,#WIDTH', A, B, 9, result & mask, 9)
    for op, result in [('ubfiz', a & 255), ('SBFIZ', signed(a, 8))]:
        p.case(f'{op} {r}0,{r}2,#(1+2),#WIDTH', A, B, 4, (result << 3) & mask, 4)
    p.case(f'BFI {r}2,{r}2,#(8*2),#8; mov x0,x2', A, B, 2,
           (a & ~(255 << 16)) | ((a & 255) << 16), 2)
    p.case(f'BFXIL {r}3,{r}2,#({bits}-WIDTH),#8; mov x0,x3', A, B, 8, (b & ~255) | top, 8)
    p.case(f'BFC {r}2,#3,#8; mov x0,x2', A, B, 0, a & ~(255 << 3), 0)
    for k in (0, 1, bits//2, bits-1):
        p.case(f'EXTR {r}0,{r}2,{r}3,#({k+1}-1)', A, B, 15, ((a << bits | b) >> k) & mask, 15)
    p.case(f'ROR {r}0,{r}2,#0b111', A, B, 7, ((a >> 7) | (a << (bits-7))) & mask, 7)
    p.case(f'RBIT {r}0,{r}2', A, B, 6, int(f'{a:0{bits}b}'[::-1], 2), 6)
    data = a.to_bytes(bits//8, 'little')
    for op, size in [('REV', len(data)), ('rev16', 2), ('rev32', 4), ('Rev64', 8)]:
        if bits == 32 and size > 2 and op != 'REV':
            continue
        rev = b''.join(data[i:i+size][::-1] for i in range(0, len(data), size))
        p.case(f'{op} {r}0,{r}2', A, B, 13, int.from_bytes(rev, 'little'), 13)
    return p


def products():
    p = Program()
    sign = 1 << 63
    for a, b in [(0, MASK), (MASK, MASK), (sign, sign), (sign, MASK), (sign-1, sign-1),
                 (A, B), (A, sign-1), (0xFFFFFFFF00000001, 0x1FFFFFFFF), (B, 3)]:
        p.case('UMULH X0,X2,X3', a, b, 12, (a*b) >> 64, 12)
        high = (signed(a, 64)*signed(b, 64)) >> 64
        p.case('Smulh X2,x2,X3; mov x0,x2', a, b, 1, high & MASK, 1)
    return p


def rejections(folder):
    invalid = ['rev64 w0,w1', 'rev32 w0,w1', 'rev16 x0,w1', 'rbit w0,x1', 'rev sp,x1',
               'rbit x0,#1', 'umulh x0,x1,w2', 'smulh x0,w1,x2', 'smulh sp,x1,x2',
               'umulh x0,x1,#1', 'rorv w0,w1,x2', 'lslv x0,x1,#7', 'extr x0,x1,x2,#(32+32)',
               'ubfx w0,w1,#(16+15),#2', 'sbfiz x0,x1,#0,#0', 'bfxil w0,x1,#1,#8']
    src, image = folder / 'bad.aarch64.s', folder / 'bad.zx'
    for statement in invalid:
        src.write_text(f'.text\nmain:\n{statement}\nret\n')
        clang = run('clang-19', '--target=aarch64-linux-gnu', '-c', src, '-o', folder / 'bad.o')
        if clang.returncode != 1 or b':3:' not in clang.stderr:
            raise RuntimeError(f'Clang did not reject {statement}: {clang.stderr!r}')
        zx = run(COMPILER, 'build', src, '--target', 'zx', '-o', image)
        if zx.returncode <= 0 or image.exists() or b'AArch64 line 3:' not in zx.stderr:
            raise RuntimeError(f'ZX did not reject {statement}: {zx.stderr!r}')
    print(f'{len(invalid)} invalid forms rejected by both Clang and the SDK')


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='arm64-bitfield-') as tmp:
        for width in (32, 64):
            shifts(width).check(Path(tmp), f'variable{width}')
            fields(width).check(Path(tmp), f'fields{width}')
        products().check(Path(tmp), 'products')
        rejections(Path(tmp))
