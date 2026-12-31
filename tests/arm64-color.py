"""Run compiled NEON color conversions on padded, misaligned scanlines."""
from pathlib import Path
import runpy
import tempfile

fx = runpy.run_path(str(Path(__file__).with_name('arm64-fp-extra.py')))
SOURCE = b'''
#include <arm_neon.h>
void gray(const uint8_t *src, uint8_t *dst, unsigned width, int si, int di) {
    for (int row=0; row<2; row++) {
        const uint8_t *p=src+row*si;
        uint8_t *q=dst+row*di;
        unsigned n=width;
        while (n>=8) {
            uint8x8x3_t a=vld3_u8(p);
            uint16x8_t s=vmull_u8(a.val[0],vdup_n_u8(77));
            s=vmlal_u8(s,a.val[1],vdup_n_u8(150));
            s=vmlal_u8(s,a.val[2],vdup_n_u8(29));
            vst1_u8(q,vrshrn_n_u16(s,8));
            p+=24; q+=8; n-=8;
        }
        while (n--) {
            *q++=(77*p[0]+150*p[1]+29*p[2]+128)>>8;
            p+=3;
        }
    }
}
void rgb565(const uint8_t *src, uint16_t *dst, unsigned width, int si, int di) {
    for (int row=0; row<2; row++) {
        const uint8_t *p=src+row*si;
        uint16_t *q=dst+row*di;
        unsigned n=width;
        while (n>=8) {
            uint8x8x3_t a=vld3_u8(p);
            uint16x8_t r=vshll_n_u8(a.val[0],8), g=vshll_n_u8(a.val[1],8);
            uint16x8_t b=vshll_n_u8(a.val[2],8);
            vst1q_u16(q,vsriq_n_u16(vsriq_n_u16(r,g,5),b,11));
            p+=24; q+=8; n-=8;
        }
        while (n--) {
            *q++=((p[0]&248)<<8)|((p[1]&252)<<3)|(p[2]>>3);
            p+=3;
        }
    }
}
// Force alpha opaque and quantize green in place.
void opaque(uint32_t *p, unsigned n) {
    while (n>=4) {
        uint32x4_t a=vld1q_u32(p);
        a=vorrq_u32(vbicq_u32(a,vdupq_n_u32(0xf00)),vdupq_n_u32(0xff000000));
        vst1q_u32(p,a);
        p+=4; n-=4;
    }
    while (n--) { *p=(*p&~0xf00U)|0xff000000U; p++; }
}
'''


def compiled():
    raw = fx['checked']('clang-19', '--target=arm64-apple-darwin', '-std=c99',
                        '-ffreestanding', '-O2', '-fno-unroll-loops', '-fno-vectorize',
                        '-fno-slp-vectorize', '-S', '-x', 'c', '-', '-o', '-', data=SOURCE)
    lines = [line.split(';')[0].strip() for line in raw.decode().splitlines()]
    return '\n'.join(line for line in lines if line and not line.startswith('.')) + '\n'


# Aligned label, unaligned RGB triplets, black/white and primary colors.
DATA = bytes.fromhex('a5 000000 ffffff ff0000 00ff00 0000ff') + bytes(
    (i*79+17) % 256 for i in range(112))
RODATA = '\n.section .rodata\n.p2align 4\nrgb:\n' + ''.join(
    '.byte ' + ','.join(map(str, DATA[i:i+16])) + '\n' for i in range(0, len(DATA), 16)) + '.text\n'
BAD = ['movi.1d v0,#0', 'movi.2d v0,#1', 'movi.16b v0,#1,lsl #0', 'mvni.8b v0,#2',
       'movi.4s v0,#256', 'mvni.4s v0,#1,msl #24', 'movi.8h v0,#9,msl #8',
       'bic.4s v0,#1,msl #8', 'orr.8h v0,#1,lsl #16', 'orr.16b v0,#255',
       'bic v0.2d,#1', 'orr v0.4s,#-1', 'and.4s v0,v1,v2', 'bit.8b v0,v1.8b,v2',
       'bsl.16b v0,v1', 'not.8b v0,v1,v2']


def masks():
    for op in ('orr', 'bic', 'movi', 'mvni'):
        for shape in ('4h', '8h', '2s', '4s'):
            last = 8 if shape.endswith('h') else 24
            yield f'ldr q0,rgb; {op}.{shape} v0,#165,lsl #{last}'
            yield f'ldr q0,rgb; {op} v0.{shape},#90'
    for op in ('movi', 'mvni'):
        for shift in (8, 16):
            yield f'{op}.4s v0,#128,msl #{shift}'
    yield 'movi.2d v0,#0xff00ff00ff00ff00'
    yield 'movi d0,#0x00ffff0000ffff00'
    for op in ('and', 'orr', 'orn', 'bic', 'eor', 'bsl', 'bit', 'bif', 'mvn', 'not'):
        for shape in ('8b', '16b'):
            args = 'v0,v0' if op in ('mvn', 'not') else 'v0,v1,v0'
            yield f'ldr q0,rgb; ldr q1,rgb+16; {op}.{shape} {args}'


def rows():
    for width in (0, 3, 4, 7, 8, 9, 16, 17):
        for fn in ('gray', 'rgb565', 'opaque'):
            # Compare every output byte including the padding around both rows.
            setup = ('sub sp,sp,#96; adr x0,rgb; ldp q0,q1,[x0]; stp q0,q1,[sp]; '
                     'ldp q0,q1,[x0,#32]; stp q0,q1,[sp,#32]; ldp q0,q1,[x0,#64]; '
                     'stp q0,q1,[sp,#64]; ')
            if fn == 'opaque':
                setup += f'add x0,sp,#4; mov w1,#{width}; '
            else:
                # Reverse one stride for odd widths, keeping each scalar aligned.
                size = 1 if fn == 'gray' else 2
                si = -59 if width % 2 else 59
                di = 21 if width % 2 else -21
                setup += (f'add x0,x0,#{1-min(si,0)}; add x1,sp,#{size*(1-min(di,0))}; '
                          f'mov w2,#{width}; mov w3,#{si}; mov w4,#{di}; ')
            for chunk in range(6):
                prefix = setup + f'bl _{fn}; ' if chunk == 0 else ''
                suffix = '; add sp,sp,#96' if chunk == 5 else ''
                yield prefix + f'ldr q0,[sp,#{16*chunk}]' + suffix


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='arm64-color-') as folder:
        tmp = Path(folder)
        lower = fx['lower_driver'](tmp)
        fx['reject_forms'](lower, BAD, RODATA)
        asm = compiled()
        for op in ('movi.8b', 'ld3.8b', 'umlal.8h', 'raddhn.8b', 'shll.8h', 'sri.8h',
                   'and.16b', 'orr.4s'):
            assert op + '\t' in asm, op
        probes = [*masks(), *rows()]
        fx['verify'](tmp, True, lower, *fx['observations'](probes, RODATA, asm))
