"""Verify exact rounded RGBA premultiplication, guard bytes and scalar tails."""
from pathlib import Path
from subprocess import run
from tempfile import TemporaryDirectory

from arm32_abi import setup
from arm32_units import compile_unit, verify
from arm32_vfp import check

ALPHA = (0, 255, 1, 254, 127, 128, 2, 253, 64, 192, 129)
LENGTHS = (0, 1, 2, 3, 7, 8, 9, 11, 15, 16, 17, 23, 24, 25, 31, 32, 33)
KERNEL = '''
#include <arm_neon.h>
extern void compact(unsigned char *);
static inline uint8x8_t scale(uint8x8_t c, uint8x8_t a) {
    uint16x8_t t=vmlal_u8(vdupq_n_u16(128),c,a);
    return vshrn_n_u16(vsraq_n_u16(t,t,8),8);
}
void premultiply(unsigned char *p, unsigned n) {
    while (n>=8) {
#ifdef COMPACT
        compact(p);
#else
        uint8x8x4_t x=vld4_u8(p);
        for (int c=0;c<3;c++) x.val[c]=scale(x.val[c],x.val[3]);
        vst4_u8(p,x);
#endif
        p+=32; n-=8;
    }
    for (;n;n--,p+=4) for (int c=0;c<3;c++) {
        unsigned t=p[c]*p[3]+128;
        p[c]=(t+(t>>8))>>8;
    }
}
'''
CALLER = '''
extern int getchar(void),putchar(int);
extern void premultiply(unsigned char *,unsigned);
int main(void) {
    static unsigned char pixels[134]={INPUTS};
    unsigned n=getchar();
    premultiply(pixels+1,n);
    for (unsigned i=0;i<134;i++) putchar(pixels[i]);
    return 0;
}
'''


def compact(mode):
    lines = ['.syntax unified', '.fpu neon', '.text', '.'+mode, '.global compact',
             '.type compact,%function']
    if mode == 'thumb':
        lines.append('.thumb_func')
    lines += ['compact:', 'vld4.8 {d0-d3},[r0]', 'vmov.i16 q8,#128']
    for c in range(3):
        lines += [f'vmull.u8 q9,d{c},d3', 'vadd.i16 q9,q8', 'vsra.u16 q9,#8',
                  f'vshrn.i16 d{c},q9,#8']
    return ('\n'.join(lines+['vst4.8 {d0-d3},[r0]', 'bx lr'])+'\n').encode()


def pixels(n):
    data = bytearray([0xa5])
    for i in range(33):
        a = ALPHA[i % len(ALPHA)]
        rgb = (255, (73*i+127)&255, (251*i+128)&255)
        data.extend((v*a+127)//255 if i<n else v for v in rgb)
        data.append(a)
    return bytes(data+b'\x5a')


INVALID = ('vadd.16 q0,q1', 'vmul.i64 q0,q1', 'vadd.i16 d0,q0', 'vsub.i8 q0,d1',
           'vsra.u16 q0,#0', 'vrsra.s8 d0,#9', 'vrshr.i16 q0,#8', 'vshr.u8 s0,#4')


def cases():
    values = (0xffff800100ff007f, 0x0080ffff00ff8080, 0)
    for w in (8, 16, 32, 64):
        for op in ('vshr', 'vrshr', 'vsra', 'vrsra'):
            for kind in ('s', 'u'):
                for shift in (1, w):
                    yield 0xa8c00013, f'{op}.{kind}{w} d0,{shift}', values
        for op in ('vadd', 'vsub', 'vmul'):
            if w<64 or op!='vmul':
                yield 2, f'{op}.i{w} d0,d1', values


if __name__ == '__main__':
    with TemporaryDirectory(prefix='arm32-alpha-') as folder:
        tmp = Path(folder)
        setup(tmp)
        opts = ('-mfpu=neon', '-mfloat-abi=softfp')
        for mode in ('arm', 'thumb'):
            inputs = ','.join(map(str,pixels(0)))
            source = CALLER.replace('INPUTS', inputs)
            caller = compile_unit(mode, source, '-fno-vectorize', '-fno-slp-vectorize', *opts)
            for short in (False, True):
                code = compile_unit(mode, KERNEL, *opts, '-DCOMPACT' if short else '-O3')
                units = [caller, code]
                if short:
                    units.append(compact(mode))
                else:
                    assert all(op in code for op in (b'vld4.8', b'vst4.8', b'vmlal.u8', b'vshr.u16', b'vaddhn.i16'))
                verify(tmp, units, LENGTHS)
                for n in LENGTHS:
                    ref = run(['qemu-arm', tmp/'native'], input=bytes([n]), check=True, stdout=-1)
                    assert ref.stdout == pixels(n), (mode, short, n)
            print(mode, len(LENGTHS), 'lengths per kernel matched exact RGBA, QEMU, C99 and both saved ZX paths')
        check(tmp, cases, INVALID)
