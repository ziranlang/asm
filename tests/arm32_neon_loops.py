"""Compare real Clang vector mask loops, scalar tails and untouched guards."""
from pathlib import Path
from tempfile import TemporaryDirectory

from arm32_abi import setup
from arm32_units import compile_unit, verify
from arm32_vfp import check

LOOPS = '''
void mask(unsigned *p, unsigned n) {
    for (unsigned i=0; i<n; ++i) p[i]=(p[i]&~0x3f00u)|0x1700u;
}
void tag(unsigned short *p, unsigned n) {
    for (unsigned i=0; i<n; ++i) p[i]=(p[i]&0xff3fu)|0x80u;
}
'''
CALLER = '''
extern int getchar(void), putchar(int);
extern void mask(unsigned *,unsigned), tag(unsigned short *,unsigned);
int main(void) {
    unsigned a[35], n=getchar();
    unsigned short b[35];
    for (unsigned i=0;i<35;i++) {
        a[i]=0xabcdef01u+i*0x1234567u;
        b[i]=0xf00du-i*71;
    }
    mask(a+1,n);
    tag(b+1,n);
    for (unsigned i=0;i<35;i++) {
        for (unsigned j=0;j<32;j+=8) putchar((a[i]>>j)&255);
        putchar(b[i]&255);
        putchar(b[i]>>8);
    }
    return 0;
}
'''
INVALID = ('vbic.i32 q0,#0x1234', 'vorr.i16 d1,#0x10000', 'vand.i16 d0,#0xfe',
           'vorr.i32 d1,#0x12ff', 'vorr.i8 d0,#1', 'vbic.i64 q0,#1',
           'vorr.i32 s0,#1', 'vorr.i32 q0,q1,#0xff', 'vbic.i16 q0,#-256')


def cases():
    initial = (0x81ff00deab345678, 0x55aa1234ffee807f, 0)
    for w in (16, 32):
        for shift in range(0, w, 8):
            for op in ('vbic', 'vorr', 'vand'):
                mask = 0xa5 << shift
                if op == 'vand':
                    mask ^= (1 << w)-1
                for reg, tail in (('d0', ''), ('q0', '\nvmov d0,d1')):
                    yield 0xa8c00013, f'{op}.i{w} {reg},#{mask:#x}' + tail, initial
    for ins in ('vbic.s32 d0,#-2147483648', 'vorr.u16 d0,0x1200',
                'vand.i16 d0,#-2', 'vorr.i32 q0,#0'):
        yield 2, ins, initial


if __name__ == '__main__':
    with TemporaryDirectory(prefix='arm32-loops-') as folder:
        tmp = Path(folder)
        setup(tmp)
        for mode in ('arm', 'thumb'):
            loops = compile_unit(mode, LOOPS, '-O3', '-mfpu=neon', '-mfloat-abi=softfp')
            for name in (b'vld1.', b'vst1.', b'vbic.i', b'vorr.i'):
                for width in (b'16', b'32'):
                    assert name+width in loops, (mode, name, width)
            caller = compile_unit(mode, CALLER, '-fno-vectorize', '-fno-slp-vectorize')
            count = verify(tmp, [caller, loops], (0, 1, 3, 4, 5, 7, 8, 9, 15, 16, 17, 31, 32, 33))
            print(mode, count, 'loop lengths matched QEMU, C99 and both saved ZX paths')
        check(tmp, cases, INVALID)
