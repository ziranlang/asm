"""Run Clang 19 scalar workloads through Linux AArch64, lowered C99 and saved ZX."""
from math import gcd
from pathlib import Path
import re
import struct
import tempfile

from portable import COMPILER, READER, RUNNER, run

# Clang sees runtime inputs and owns the complete call graph, including stack
# layout, register selection and the little-endian observation loop.
SOURCE = r'''
typedef unsigned long U;
extern int getchar(void);
extern int putchar(int);
#define KEEP __attribute__((noinline))
KEEP U readword(void) {
    U value = 0;
    for (int i = 0; i < 8; ++i) value |= (U)getchar() << (8*i);
    return value;
}
KEEP void emit(U value) {
    for (int i = 0; i < 8; ++i) {
        putchar(value & 255);
        value >>= 8;
    }
}
KEEP long divide(long a, long b) { return a/b + a%b; }
KEEP long decimal(long a) { return a/1000 + a%1000; }
KEEP U divpair(int a, int b) {
    return ((U)(unsigned)(a/b) << 32) | (unsigned)(a%b);
}
struct __attribute__((packed)) Record { unsigned char tag; short x; int y; U z; };
KEEP U score(const struct Record *p) {
    return p->z + (long)p->x*p->y + p->tag;
}
KEEP U reduce(U a, U b) {
    while (b) { U rem = a%b; a = b; b = rem; }
    return a;
}
KEEP U mix(U a, U b) {
    U high = ((unsigned __int128)a*b) >> 64;
    return high ^ (a*0x9e3779b97f4a7c15UL + b);
}
int main(void) {
    int count = getchar();
    while (count-- > 0) {
        U a = readword(), b = readword();
        struct Record rec = {a, a >> 8, a >> 24, b};
        emit(divide(a,b));
        emit(decimal(a));
        emit(divpair(a,b));
        emit(score(&rec));
        emit(reduce(b,a));
        emit(mix(a,b));
    }
    return 0;
}
'''

# Only the native reference needs the Linux AArch64 syscall boundary.
LINUX = '''.text
.global _start
_start:
    bl main
    mov x8,#93
    svc #0
getchar:
    sub sp,sp,#16
    mov x8,#63
    mov x0,#0
    b io
putchar:
    mov x8,#64
    sub sp,sp,#16
    strb w0,[sp]
    mov x0,#1
io:
    mov x1,sp
    mov x2,#1
    svc #0
    cmp x0,#1
    ldrb w0,[sp]
    csinv w0,w0,wzr,eq
    add sp,sp,#16
    ret
'''
MASK = (1 << 64) - 1
PAIRS = [(0, 1), (1, -1), (-1, 1), (-91, 7), (91, -7), (-1001, -17),
         (999, 1000), (-999, 1000), (1000, -999), (-(1 << 63), 3),
         ((1 << 63)-1, -123456789), (-(1 << 31), 7), (-32769, -(1 << 31)),
         (0x800000FFFF80FE, 0xFFF0000087654321),
         (0xFEDCBA9876543210, 0xABCDEF123456789), (7540113804746346429, 4660046610375530309)]
FIELDS = ('divide', 'decimal', 'divpair', 'score', 'reduce', 'mix')


def signed(x, bits):
    sign = 1 << (bits-1)
    return (x & (sign-1)) - (x & sign)


def divide(a, b):
    # C signed division truncates toward zero, even above binary64 precision.
    q = abs(a)//abs(b)
    if (a < 0) != (b < 0):
        q = -q
    return q, a-q*b


def model(a, b):
    x, y = signed(a, 64), signed(b, 64)
    q, r = divide(signed(a, 32), signed(b, 32))
    return (sum(divide(x, y)), sum(divide(x, 1000)), (q << 32) | (r & 0xffffffff),
            b + signed(a >> 8, 16)*signed(a >> 24, 32) + (a & 255), gcd(a, b),
            ((a*b) >> 64) ^ (a*0x9e3779b97f4a7c15 + b))


def checked(*args, data=b''):
    result = run(*args, input=data)
    if result.returncode or result.stderr:
        raise RuntimeError(f'{args}: exit {result.returncode}: {result.stderr[:800]!r}')
    return result.stdout


def main(tmp):
    pairs = [(a & MASK, b & MASK) for a, b in PAIRS]
    inputs = bytes([len(pairs)]) + b''.join(struct.pack('<QQ', *pair) for pair in pairs)
    expected = [v & MASK for pair in pairs for v in model(*pair)]

    def verify(name, executable, *args):
        output = checked(executable, *args, data=inputs)
        if len(output) != len(expected)*8:
            raise RuntimeError(f'{name}: expected {len(expected)*8} bytes, got {len(output)}')
        for i, (actual,) in enumerate(struct.iter_unpack('<Q', output)):
            if actual != expected[i]:
                row, column = divmod(i, len(FIELDS))
                raise RuntimeError(f'{name}: {FIELDS[column]}{pairs[row]}: '
                                   f'got {actual:#x}, expected {expected[i]:#x}')
        print(f'{name}: {len(expected)} full-width results matched')

    clang = ['clang-19', '--target=aarch64-linux-gnu']
    asm = checked(*clang, '-O3', '-S', '-x', 'c', '-', '-o', '-', data=SOURCE.encode())
    for pattern in (r'sdiv\s+x', r'sdiv\s+w', r'msub\b', r'smulh\b', r'umulh\b', r'madd\b',
                    r'ldursh\b', r'ldursw\b', r'ldur\s+x', r'smaddl\b', r'udiv\b', r'cbz\b', r'cbnz\b'):
        if not re.search(r'^\s*' + pattern, asm.decode(), re.M):
            raise RuntimeError(f'Clang did not emit {pattern}')
    native, lower, host = tmp / 'native', tmp / 'lower', tmp / 'host'
    checked(*clang, '-nostdlib', '-static', '-fuse-ld=lld-19', '-x', 'assembler', '-',
            '-o', native, data=LINUX.encode() + asm)
    verify('Clang 19 / qemu-aarch64', 'qemu-aarch64', native)
    checked('cc', '-std=c99', '-Wall', '-Wextra', '-Werror', Path(__file__).resolve().with_name('arm64.c'),
            '-o', lower)
    lowered = checked(lower, data=asm)
    checked('cc', '-std=c99', '-O2', '-x', 'c', '-', '-o', host, data=lowered)
    verify('lowered C99', host)
    for suffix, source in [('c', lowered), ('aarch64.s', asm)]:
        src, image = tmp / ('optimized.' + suffix), tmp / (suffix + '.zx')
        src.write_bytes(source)
        checked(COMPILER, 'build', src, '--target', 'zx', '-o', image)
        src.unlink()
        checked(READER, image)
        verify(suffix + ' / saved ZX', RUNNER, image)


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='arm64-optimized-') as folder:
        main(Path(folder))
