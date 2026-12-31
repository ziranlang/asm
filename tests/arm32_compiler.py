"""Exercise actual Clang instruction selection against independent source oracles."""
from pathlib import Path
from subprocess import run
from tempfile import TemporaryDirectory

from arm32 import BUILD, HERE, START

CLANG = ['clang-19', '--target=armv7-linux-gnueabi', '-mcpu=cortex-a9']
# Build the reference ABI functions for a CPU with hardware division. Only
# the QEMU executable links these functions. The input targets Cortex-A9.
EABI_REF = b'''
typedef unsigned long long u64;
u64 __aeabi_llsl(u64 x, unsigned n) { return x << n; }
u64 __aeabi_llsr(u64 x, unsigned n) { return x >> n; }
long long __aeabi_lasr(long long x, unsigned n) { return x >> n; }
__attribute__((weak)) int __aeabi_idiv(int x, int y) { return x / y; }
__attribute__((weak)) unsigned __aeabi_uidiv(unsigned x, unsigned y) { return x / y; }
__attribute__((weak)) unsigned long long __aeabi_idivmod(int x, int y) {
    return (unsigned)(x / y) | ((unsigned long long)(unsigned)(x % y) << 32);
}
__attribute__((weak)) unsigned long long __aeabi_uidivmod(unsigned x, unsigned y) {
    return (x / y) | ((unsigned long long)(x % y) << 32);
}
// Independent restoring division, with no dependency on a target runtime.
void reference_pairs(u64 *pair, unsigned sign) {
    u64 x = pair[0], y = pair[1], q = 0, r = 0;
    unsigned xn = sign && (x >> 63), yn = sign && (y >> 63);
    if (xn) x = -x;
    if (yn) y = -y;
    for (unsigned i = 0; i < 64; i++) {
        r = (r << 1) | (x >> 63);
        x <<= 1;
        q <<= 1;
        if (r >= y) { r -= y; q++; }
    }
    pair[0] = xn != yn ? -q : q;
    pair[1] = xn ? -r : r;
}
'''
PAIR_ABI = b'''
.global __aeabi_ldivmod, __aeabi_uldivmod
.type __aeabi_ldivmod,%function
.type __aeabi_uldivmod,%function
__aeabi_ldivmod:
    push {r0-r4,lr}
    mov r1,#1
    b .Ldivide
__aeabi_uldivmod:
    push {r0-r4,lr}
    mov r1,#0
.Ldivide:
    mov r0,sp
    bl reference_pairs
    pop {r0-r4,pc}
'''
PREFETCH = b'''
extern int getchar(void);
int main(void) {
    unsigned x = getchar() & 15;
    int b[32];
    __builtin_prefetch(b + 16 + x, 1, 3);
    __builtin_prefetch(b + 5, 0, 1);
    __builtin_prefetch(b + 16 - x);
    return x + 3;
}
'''
SWITCH = b'''
extern int getchar(void);
int main(void) {
    unsigned x = getchar(), y = getchar();
    switch (x) {
    case 0: return y * 7;
    case 1: return y + 8;
    case 2: return y * 13;
    case 3: return y ^ 17;
    case 4: return y - 2;
    case 5: return y & 41;
    default: return 37;
    }
}
'''
SELECT = {bytes([x, y]): value & 255 for y in (1, 253)
          for x, value in enumerate((y * 7, y + 8, y * 13, y ^ 17, y - 2, y & 41, 37))}
TABLE = '.thumb; anchor: tbb [pc,r0]; .byte (dest-(anchor+4))/2; dest: bx lr'
BAD = tuple(TABLE.replace(old, new) for old, new in (
    ('.thumb', '.arm'), ('[pc,r0]', '[r1,r0]'), ('[pc,r0]', '[pc,sp]'),
    ('[pc,r0]', '[pc,pc]'), ('[pc,r0]', '[pc,r0,lsl #1]'), ('[pc,r0]', 'pc,r0'),
    ('+4', '+2'), ('/2', '/4'), ('dest-', 'missing-'), ('anchor+', 'dest+'),
    ('.byte', '.short'), ('tbb', 'tbh'), ('.byte', 'nop; .byte'),
    ('(dest-(anchor+4))/2', '3'), ('[pc,r0]', '[pc,r0]!'),
)) + ('bl __aeabi_llasr', 'bl __aeabi_llsl,r2', 'b __aeabi_llsr+4',
       'b __aeabi_ldiv', 'bl __aeabi_uldivmod,r3', 'bl __aeabi_div', 'b __aeabi_uidivmods', 'bl __aeabi_idiv,r0',
       'cbz r0,__aeabi_uidiv', 'bl __aeabi_idiv(PLT)+4',
       'bx lr; tab: .long missing-tab', 'bx lr; tab: .long main-absent',
       'bx lr; tab: .long main-tab-4', 'bx lr; tab: .long main-tab+1',
       'pld r0', 'pld [r0 #4]', 'pldw [r0]!', 'pli [r0],#4', 'pld [r1,#4096]', 'pld [r0,pc]',
       'pld [r0,r1,lsl #32]', 'pld [r0 r1]', 'pldeq [r0]', 'pld [r0,,r1]',
       '.thumb; pld [r0,#-256]', '.thumb; pldw [r0,-r1]', '.thumb; pli [r0,r1,lsl #4]')


def check(tmp, mode, text, expected):
    src = tmp / f'{mode}.arm.s'
    src.write_bytes(text)
    obj, ref, host, image = (tmp / name for name in ('a.o', 'ref', 'host', 'saved.zx'))
    run(CLANG + ['-c', src, '-o', obj], check=True)
    run(['ld.lld-19', '-m', 'armelf_linux_eabi', tmp / 'start.o', tmp / 'runtime.o', obj, '-o', ref], check=True)
    code = run([tmp / 'lower'], input=text, check=True, stdout=-1).stdout
    run(['cc', '-std=c99', '-x', 'c', '-', '-o', host], input=code, check=True)
    run([BUILD / 'ziran-compile', 'build', src, '--target', 'zx', '-o', image],
        check=True, stdout=-1)
    src.unlink()
    run([BUILD.parent / 'spec/zx-spec/build/zx01-check', image], check=True, stdout=-1)
    for data, value in expected.items():
        for cmd in (['qemu-arm', ref], [host], [BUILD / 'ziran-run', image]):
            proc = run(cmd, input=data, capture_output=True, timeout=5)
            assert (proc.returncode, proc.stdout, proc.stderr) == (value, b'', b''), (cmd, data, proc)
    image.unlink()


def compile_c(mode, opt, source, pic='-fPIC'):
    return run(CLANG + ['-m' + mode, opt, pic, '-S', '-x', 'c', '-', '-o', '-'],
               input=source, check=True, stdout=-1).stdout


def long_divisions(tmp, mode):
    mask = (1 << 64) - 1
    for sign in (True, False):
        kind = 'long long' if sign else 'unsigned long long'
        for op in ('/', '%'):
            source = ('extern int getchar(void);int main(void){'
                      f'{kind} x=getchar()*0x123456789abcdefULL;'
                      f'{kind} y=(getchar()-127LL)*0x100000001LL+3;'
                      f'unsigned long long z=x{op}y;return z^(z>>32);}}').encode()
            text = compile_c(mode, '-O2', source)
            assert (b'__aeabi_ldivmod' if sign else b'__aeabi_uldivmod') in text
            expected = {}
            for a, b in ((0, 1), (1, 127), (128, 127), (128, 128), (255, 125), (8, 99), (18, 255)):
                x, y = (a * 0x123456789abcdef) & mask, (b - 127) * 0x100000001 + 3
                if sign and x >> 63:
                    x -= 1 << 64
                if not sign:
                    y &= mask
                q = abs(x) // abs(y) * (-1 if (x < 0) != (y < 0) else 1)
                z = q if op == '/' else x - q * y
                expected[bytes([a, b])] = (z ^ (z >> 32)) & 255
            check(tmp, mode, text, expected)


def shifts(tmp, mode):
    for name, expr in (('llsl', 'x<<y'), ('llsr', 'x>>y'), ('lasr', '(long long)x>>y')):
        source = ('extern int getchar(void);int main(void){'
                  'unsigned long long x=getchar()*0x123456789abcdefULL;unsigned y=getchar();'
                  f'unsigned long long z={expr};return z^(z>>32);}}').encode()
        expected = {}
        for byte in (5, 128):
            x = byte * 0x123456789abcdef % (1 << 64)
            if name == 'lasr' and x >> 63:
                x -= 1 << 64
            for count in (0, 1, 17, 31, 32, 33, 63):
                z = x << count if name == 'llsl' else x >> count
                expected[bytes([byte, count])] = (z ^ (z >> 32)) & 255
        for opt in ('-Oz', '-O2'):
            text = compile_c(mode, opt, source)
            assert (('__aeabi_' + name).encode() in text) == (opt == '-Oz')
            check(tmp, mode, text, expected)


def divisions(tmp, mode):
    for sign in (True, False):
        for op in ('/', '%'):
            expr = 'int x=getchar()-128,y=getchar()-127;' if sign else (
                'unsigned x=getchar()*0x01010101u,y=getchar()+1u;')
            source = 'extern int getchar(void);int main(void){' + expr + 'return x' + op + 'y;}'
            name = '__aeabi_' + ('i' if sign else 'ui') + ('div' if op == '/' else 'divmod')
            expected = {}
            for a, b in ((0, 124), (1, 135), (255, 119), (218, 130), (128, 255), (255, 0)):
                x, y = (a - 128, b - 127) if sign else (a * 0x01010101, b + 1)
                q = abs(x) // abs(y) * (-1 if (x < 0) != (y < 0) else 1)
                expected[bytes([a, b])] = (q if op == '/' else x - q * y) & 255
            for opt in ('-O0', '-O2'):
                text = compile_c(mode, opt, source.encode())
                assert name.encode() in text
                check(tmp, mode, text, expected)
    local = f'''.syntax unified
.global main
.{mode}
{'.thumb_func' if mode == 'thumb' else ''}
main:
    b __aeabi_idiv
__aeabi_idiv:
    mov r0,#57
    bx lr
'''
    check(tmp, mode, local.encode(), {b'': 57})


def suite(tmp):
    run(CLANG + ['-mcpu=cortex-a15', '-O2', '-x', 'c', '-c', '-', '-o', tmp / 'runtime.o'],
        input=EABI_REF, check=True)
    run(CLANG + ['-x', 'assembler', '-c', '-', '-o', tmp / 'start.o'], input=START + PAIR_ABI, check=True)
    run(['cc', '-std=c99', '-Wall', '-Wextra', '-Werror', HERE / 'arm32.c',
         '-o', tmp / 'lower'], check=True)
    for statement in BAD:
        bad = run([tmp / 'lower'], input=f'main: {statement}; bx lr'.encode(), capture_output=True)
        assert bad.returncode == 1 and b'ARM line' in bad.stderr and not bad.stdout, statement
    for pic in ('-fPIC', '-fno-pic'):
        for opt in ('-O2', '-Oz'):
            text = compile_c('arm', opt, SWITCH, pic)
            assert b'\t.long\t.LBB' in text and (b'-.LJTI' in text) == (pic == '-fPIC')
            check(tmp, 'arm', text, SELECT)
    for opt in ('-O2', '-Oz'):
        text = compile_c('thumb', opt, SWITCH)
        assert b'\ttbb\t' in text
        check(tmp, 'thumb', text, SELECT)
    # Force a halfword table by putting the last case beyond TBB's reach.
    extra = b''.join(f'case {i}:return (y+{i})*{i*47+1};'.encode() for i in range(6, 48))
    text = compile_c('thumb', '-O2', SWITCH.replace(b'default:', extra + b'default:'))
    assert b'\ttbh\t' in text and b'\t.short\t' in text
    expected = {data: value for data, value in SELECT.items() if data[0] < 6}
    expected.update({bytes([i, 179]): ((179 + i) * (i * 47 + 1)) & 255 for i in range(6, 48)})
    expected[b'\xff\x00'] = 37
    check(tmp, 'thumb', text, expected)
    for mode in ('arm', 'thumb'):
        long_divisions(tmp, mode)
        shifts(tmp, mode)
        divisions(tmp, mode)
        for opt in ('-O2', '-Oz'):
            text = compile_c(mode, opt, PREFETCH)
            assert b'\tpldw\t' in text and b'\tpld\t' in text
            check(tmp, mode, text, {bytes([x]): (x & 15) + 3 for x in (0, 7, 255)})
        # An out-of-range cache hint must not access the ZX byte array or change C.
        text = f'''.syntax unified
.global main
.{mode}
{'.thumb_func' if mode == 'thumb' else ''}
main:
    mvn r1,#0
    cmp r1,#1
    pli [r1]
    pld [r1,#-8]
    movw r0,#71
    adc r0,r0,#1
    bx lr
'''
        check(tmp, mode, text.encode(), {b'': 73})
    print(f'ARM and Thumb compiler checks matched QEMU, C99 and saved ZX; {len(BAD)} rejections')


if __name__ == '__main__':
    with TemporaryDirectory(prefix='arm32-compiler-') as folder:
        suite(Path(folder))
