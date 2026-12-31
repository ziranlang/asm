"""Differential checks for compiler-selected ARM memory calls and object layouts."""
from pathlib import Path
from subprocess import run
from tempfile import TemporaryDirectory

from arm32_compiler import CLANG, HERE, START, check

# Only QEMU links this C implementation. Snapshot the source for memmove so
# the reference does not depend on the lowerer's traversal direction.
REFERENCE = b'''
typedef unsigned char byte;
__attribute__((weak)) void *memcpy(byte *d, const byte *s, unsigned n) {
    for (unsigned i=0; i<n; ++i) d[i]=s[i];
    return d;
}
void *memmove(byte *d, const byte *s, unsigned n) {
    byte tmp[128];
    if (n>sizeof tmp) __builtin_trap();
    memcpy(tmp,s,n);
    return memcpy(d,tmp,n);
}
void *memset(byte *d, int c, unsigned n) {
    for (unsigned i=0; i<n; ++i) d[i]=c;
    return d;
}
#define ABI(A) \\
void __aeabi_memcpy##A(byte *d,const byte *s,unsigned n){memcpy(d,s,n);} \\
void __aeabi_memmove##A(byte *d,const byte *s,unsigned n){memmove(d,s,n);} \\
void __aeabi_memset##A(byte *d,unsigned n,int c){memset(d,c,n);} \\
void __aeabi_memclr##A(byte *d,unsigned n){memset(d,0,n);}
ABI()
ABI(4)
ABI(8)
'''

RECORD = b'''
extern int getchar(void);
struct Record { unsigned long long tag; unsigned char a[64], b[64]; } record;
int main(void) {
    unsigned n=getchar()&31, reverse=getchar();
    unsigned char *a=record.a+OFFSET, *b=record.b+OFFSET;
    for(unsigned i=0;i<64;i++) record.a[i]=i*13+3;
    __builtin_memcpy(b,a,n);
    __builtin_memset(a,0x1ab,n);
    if (reverse) __builtin_memmove(b,b+8,n);
    else __builtin_memmove(b+8,b,n);
    __builtin_memset(a+8,0,n);
    unsigned result=0;
    for(unsigned i=0;i<64;i++) result=result*31+record.a[i]+record.b[i]*7;
    return result;
}
'''
BAD = ('bl __aeabi_memcpy2', 'b __aeabi_memmove16', 'bl __aeabi_memset32',
       'bl __aeabi_memclr0', 'bl __aeabi_memclear', 'bl memcpy,r1',
       'bl memmove(PLT)+4', 'cbz r0,memset', 'bl __aeabi_memcpy8extra')


def compile_record(source, mode, eabi, opt='-O2'):
    triple = 'armv7-none-eabi' if eabi else 'armv7-linux-gnueabi'
    return run(['clang-19', '--target=' + triple, '-mcpu=cortex-a9', '-m' + mode, opt,
                '-fno-vectorize', '-fno-slp-vectorize', '-fno-pic', '-S', '-x', 'c', '-',
                '-o', '-'], input=source, check=True, stdout=-1).stdout


def record_result(offset, n, reverse):
    a = bytearray((13*i + 3) & 255 for i in range(64))
    b = bytearray(64)
    b[offset:offset+n] = a[offset:offset+n]
    a[offset:offset+n] = b'\xab' * n
    dst, src = (offset, offset+8) if reverse else (offset+8, offset)
    b[dst:dst+n] = b[src:src+n]
    a[offset+8:offset+8+n] = bytes(n)
    result = 0
    for x, y in zip(a, b):
        result = (31*result + x + 7*y) & 255
    return result


def assembly(mode, body):
    header = '.syntax unified\n.global main\n.' + mode + '\n'
    if mode == 'thumb':
        header += '.thumb_func\n'
    return (header + 'main:\n' + body).encode()


def suite(tmp):
    run(CLANG + ['-x', 'assembler', '-c', '-', '-o', tmp / 'start.o'], input=START, check=True)
    run(CLANG + ['-O1', '-ffreestanding', '-fno-builtin', '-x', 'c', '-c', '-',
                 '-o', tmp / 'runtime.o'], input=REFERENCE, check=True)
    run(['cc', '-std=c99', '-Wall', '-Wextra', '-Werror', HERE / 'arm32.c',
         '-o', tmp / 'lower'], check=True)
    for statement in BAD:
        bad = run([tmp / 'lower'], input=f'main: {statement}; bx lr'.encode(), capture_output=True)
        assert bad.returncode == 1 and b'ARM line' in bad.stderr and not bad.stdout, statement
    for mode in ('arm', 'thumb'):
        for offset in (1, 4, 8):
            expected = {bytes([n, rev]): record_result(offset, n, rev)
                        for n in (0, 1, 7, 8, 9, 23, 31) for rev in (0, 1)}
            for eabi in (False, True):
                text = compile_record(RECORD.replace(b'OFFSET', str(offset).encode()), mode, eabi)
                for op in ('memcpy', 'memset', 'memmove', 'memclr') if eabi else ('memcpy', 'memset', 'memmove'):
                    suffix = str(offset) if offset > 1 else ''
                    name = '__aeabi_' + op + suffix if eabi else op
                    assert b'\t' + name.encode() + b'\n' in text, (name, mode, text)
                check(tmp, mode, text, expected)
        check(tmp, mode, assembly(mode, '''
    push {r4,lr}
    mvn r0,#0
    mov r1,r0
    mov r2,#0
    bl memmove
    mov r4,r0
    mov r1,#0
    bl __aeabi_memclr8
    mov r0,r4
    pop {r4,pc}
'''), {b'': 255})
        check(tmp, mode, assembly(mode, '''
    b memcpy
memcpy:
    mov r0,#73
    bx lr
'''), {b'': 73})
    print(f'ARM/Thumb memory helpers matched QEMU, C99 and saved ZX; {len(BAD)} rejections')


if __name__ == '__main__':
    with TemporaryDirectory(prefix='arm32-memory-') as folder:
        suite(Path(folder))
