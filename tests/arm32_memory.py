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
int memcmp(const byte *a, const byte *b, unsigned n) {
    for (unsigned i=0; i<n; ++i) if(a[i]!=b[i]) return a[i]-b[i];
    return 0;
}
int bcmp(const byte *a, const byte *b, unsigned n) { return memcmp(a,b,n)!=0; }
const byte *memchr(const byte *p, int c, unsigned n) {
    for (unsigned i=0; i<n; ++i) if(p[i]==(byte)c) return p+i;
    return 0;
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
LAYOUT = b'''
extern int getchar(void);
struct A { unsigned char pad[8], bytes[64]; unsigned long long tail; };
struct A a={{1},{3,5,8,13,21,34,55,89},0x1122334455667788ULL}, b;
unsigned char *p=a.bytes+3;
int main(void) {
    unsigned n=getchar()&31;
    __builtin_memcpy(b.bytes,a.bytes,n);
    __builtin_memset(b.bytes+4,0x9b,n);
    __builtin_memmove(b.bytes+1,b.bytes,n);
    __builtin_memset(a.bytes+8,0,n);
    return b.bytes[getchar()&31]+*p;
}
'''
BAD = ('bl __aeabi_memcmp', 'bl memchr4', 'b bcmp8', 'bl memcmp(PLT)extra',
       'bx lr; .set a,b+4; .set b,a', 'bx lr; .set a,missing+3',
       'bx lr; a: .long (a+8)+', 'bx lr; a: .long a+9999999999999999999999',
       'bx lr; a: .long (a+4', 'bx lr; a: .long a+4)', 'bx lr; .long memcpy+4',
       'bx lr; .zero 2,256', 'bx lr; .space 4,1,2',
       'bl __aeabi_memcpy2', 'b __aeabi_memmove16', 'bl __aeabi_memset32',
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


def layouts(tmp, mode):
    expected = {}
    for n in (0, 3, 7, 17):
        a = bytes([3, 5, 8, 13, 21, 34, 55, 89]) + bytes(56)
        b = bytearray(64)
        b[:n] = a[:n]
        b[4:4+n] = bytes([155]) * n
        b[1:1+n] = b[:n]
        for index in (0, 1, 3, 4, 5, 7, 18, 24):
            expected[bytes([n, index])] = b[index] + a[3]
    for opt in ('-O2', '-Oz'):
        text = compile_record(LAYOUT, mode, True, opt)
        assert (b'.set ' in text and b')+11' in text) if opt == '-Oz' else b'a+11' in text
        check(tmp, mode, text, expected)
    check(tmp, mode, assembly(mode, '''
    ldr r0,=field
    ldrb r0,[r0]
    bx lr
    .ltorg
    .data
    .set field,following-3
    .set following,base+8
base:
    .zero 5,49
    .space 3,187
'''), {b'': 187})


def searches(tmp, mode):
    header = b'''
extern int getchar(void);
unsigned char a[32]={2,0,128,255,3,128,7}, b[32]={2,0,128,1,255,7};
int main(void) {
    unsigned n=getchar()&31;
'''
    for expression, symbol, unequal in (
            ('__builtin_memcmp(a,b,n)==0', 'bcmp', 0),
            ('__builtin_memcmp(a,b,n)>0', 'memcmp', 1),
            ('__builtin_memcmp(b,a,n)<0', 'memcmp', 1)):
        source = header + f'return {expression};}}'.encode()
        text = compile_record(source, mode, False)
        assert b'\t' + symbol.encode() + b'\n' in text
        check(tmp, mode, text, {bytes([n]): unequal if n >= 4 else 1-unequal
                               for n in (0, 1, 3, 4, 6, 31)})
    source = header + b'''
    unsigned char *match=__builtin_memchr(a+1,getchar()+256,n);
    return match ? match-a : 99;
}
'''
    text = compile_record(source, mode, True)
    assert b'\tmemchr\n' in text
    expected = {}
    data = bytes([0, 128, 255, 3, 128, 7]) + bytes(25)
    for n in (0, 1, 2, 5, 31):
        for needle in (0, 128, 255, 7, 42):
            pos = data[:n].find(bytes([needle]))
            expected[bytes([n, needle])] = 99 if pos < 0 else pos+1
    check(tmp, mode, text, expected)


def stack_calls(tmp, mode):
    # The last byte of this object is the final byte of the ZX stack. Check
    # libc pointer returns before dereferencing, including an identical move.
    check(tmp, mode, assembly(mode, '''
    sub sp,sp,#32
    push {r4,r5,r6,lr}
    add r4,sp,#16
    add r5,r4,#24
    mov r0,r5
    movw r1,#0x1d3
    mov r2,#8
    bl memset
    cmp r0,r5
    bne failed
    mov r1,r0
    mov r0,r4
    mov r2,#8
    bl memcpy
    cmp r0,r4
    bne failed
    mov r1,r0
    mov r2,#8
    bl memmove
    cmp r0,r4
    bne failed
    ldrb r0,[r0,#7]
    b done
failed:
    mov r0,#0
done:
    pop {r4,r5,r6,lr}
    add sp,sp,#32
    bx lr
'''), {b'': 211})
    # Only a nonempty overlapping write invalidates the local reservation.
    for offset, count, status in ((3, 1, 1), (4, 4, 0), (2, 0, 0)):
        check(tmp, mode, assembly(mode, f'''
    push {{r4,r5,r6,lr}}
    sub sp,sp,#8
    mov r4,sp
    mov r5,#0
    str r5,[r4]
    add r0,r4,#{offset}
    mov r1,#93
    mov r2,#{count}
    ldrex r6,[r4]
    bl memset
    strex r0,r5,[r4]
    add sp,sp,#8
    pop {{r4,r5,r6,pc}}
'''), {b'': status})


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
        stack_calls(tmp, mode)
        searches(tmp, mode)
        layouts(tmp, mode)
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
