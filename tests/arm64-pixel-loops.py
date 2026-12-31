"""Compile interleaved pixel and stereo loops and execute their complete bodies."""
from pathlib import Path
import runpy
import tempfile

fx = runpy.run_path(str(Path(__file__).with_name('arm64-fp-extra.py')))
SOURCE = b'''
#include <arm_neon.h>
// Return a wrapping luma checksum and the minimum and maximum alpha.
unsigned stats(const uint8_t *p, unsigned n, unsigned seed) {
    unsigned sum = seed, lo = 255, hi = 0;
    while (n >= 16) {
        uint8x16x2_t a = vld2q_u8(p);
        unsigned l = vminvq_u8(a.val[1]), h = vmaxvq_u8(a.val[1]);
        lo = l < lo ? l : lo;
        hi = h > hi ? h : hi;
        sum += vaddvq_u8(a.val[0]);
        p += 32; n -= 16;
    }
    while (n--) {
        sum += p[0];
        lo = p[1] < lo ? p[1] : lo;
        hi = p[1] > hi ? p[1] : hi;
        p += 2;
    }
    return (sum & 255) | (lo << 8) | (hi << 16);
}
// Accumulate the absolute stereo peak span per eight-frame block.
unsigned span(const int16_t *p, unsigned n, unsigned seed) {
    while (n >= 8) {
        int16x8x2_t a = vld2q_s16(p);
        seed += vmaxvq_s16(vmaxq_s16(a.val[0],a.val[1])) -
                vminvq_s16(vminq_s16(a.val[0],a.val[1]));
        p += 16; n -= 8;
    }
    while (n--) {
        int diff = p[0]-p[1];
        seed += diff < 0 ? -diff : diff;
        p += 2;
    }
    return seed;
}
// Swap interleaved channel pairs in place, including the final short block.
void swap(uint8_t *p, unsigned n) {
    while (n >= 16) {
        uint8x16_t a = vld1q_u8(p), b = vld1q_u8(p+16);
        uint8x16_t x = vuzp1q_u8(a,b), y = vuzp2q_u8(a,b);
        vst1q_u8(p,vzip1q_u8(y,x));
        vst1q_u8(p+16,vzip2q_u8(y,x));
        p += 32; n -= 16;
    }
    while (n--) {
        uint8_t t = p[0]; p[0] = p[1]; p[1] = t;
        p += 2;
    }
}
// Transpose adjacent 2x2 tiles across two rows with an odd last pixel untouched.
void tiles(uint8_t *a, uint8_t *b, unsigned n) {
    while (n >= 16) {
        uint8x16_t x = vld1q_u8(a), y = vld1q_u8(b);
        vst1q_u8(a,vtrn1q_u8(x,y));
        vst1q_u8(b,vtrn2q_u8(x,y));
        a += 16; b += 16; n -= 16;
    }
    while (n >= 2) {
        uint8_t t = a[1]; a[1] = b[0]; b[0] = t;
        a += 2; b += 2; n -= 2;
    }
}
'''


def compiled():
    # Retain the NEON loops and scalar remainders without a second vectorization pass.
    raw = fx['checked']('clang-19', '--target=arm64-apple-darwin', '-std=c99',
                        '-ffreestanding', '-O2', '-fno-unroll-loops', '-fno-vectorize',
                        '-fno-slp-vectorize', '-S', '-x', 'c', '-', '-o', '-', data=SOURCE)
    lines = [line.split(';')[0].strip() for line in raw.decode().splitlines()]
    return '\n'.join(line for line in lines if line and not line.startswith('.')) + '\n'


# Include signed extrema, repeated minima and asymmetrical bytes at both ends.
DATA = bytes.fromhex('ab010080ff7f0000ffff') + bytes((73*i+19) % 256 for i in range(150))
RODATA = '\n.section .rodata\n.p2align 4\npixels:\n' + ''.join(
    '.byte ' + ','.join(map(str, DATA[i:i+16])) + '\n' for i in range(0, len(DATA), 16)) + '.text\n'
BAD = ['addv.2s s0,v1', 'addv.8h b0,v1', 'sminv.2d d0,v1', 'smaxv.4s s0,v1.4s',
       'umaxv.16b v0,v1', 'uminv.4h h0,v1[0]', 'addp.2d s0,v1', 'addp.2s s0,v1',
       'addv.4s s0,v1,v2', 'smaxv.8h v0.h[0],v1']


def reductions():
    for length in (0, 1, 7, 8, 9, 15, 16, 17, 31, 32, 35):
        for fn, offset in [('stats', 1), ('span', 2)]:
            yield (f'adr x0,pixels; add x0,x0,#{offset}; mov w1,#{length}; '
                   f'mov w2,#-97; bl _{fn}; fmov d0,x0')
    for op in ('addv', 'sminv', 'smaxv', 'uminv', 'umaxv'):
        for shape in ('8b', '16b', '4h', '8h', '4s'):
            yield f'ldr q0,pixels; {op}.{shape} {shape[-1]}0,v0'
    yield 'ldr q0,pixels; addp.2d d0,v0'


def permutations():
    for length in (0, 1, 2, 15, 16, 17, 31, 32, 35):
        for fn in ('swap', 'tiles'):
            # Copy 96 bytes including both guard regions. Observe every byte
            # after the in-place call, including the gap between tile rows.
            setup = ('sub sp,sp,#96; adr x3,pixels; ldp q0,q1,[x3]; stp q0,q1,[sp]; '
                     'ldp q0,q1,[x3,#32]; stp q0,q1,[sp,#32]; ldp q0,q1,[x3,#64]; '
                     'stp q0,q1,[sp,#64]; add x0,sp,#1; ')
            args = f'mov w1,#{length}' if fn == 'swap' else f'add x1,sp,#51; mov w2,#{length}'
            for chunk in range(6):
                prefix = setup + args + f'; bl _{fn}; ' if not chunk else ''
                suffix = '; add sp,sp,#96' if chunk == 5 else ''
                yield prefix + f'ldr q0,[sp,#{16*chunk}]' + suffix


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='arm64-pixels-') as folder:
        tmp = Path(folder)
        lower = fx['lower_driver'](tmp)
        fx['reject_forms'](lower, BAD, RODATA)
        asm = compiled()
        for token in ('ld2.16b', 'ld2.8h', 'umaxv.16b', 'uminv.16b', 'addv.16b',
                      'sminv.8h', 'smaxv.8h', 'uzp1.16b', 'uzp2.16b', 'zip2.16b',
                      'trn1.16b', 'trn2.16b', 'st2.8b'):
            assert token + '\t' in asm, token
        probes = [*reductions(), *permutations()]
        fx['verify'](tmp, True, lower, *fx['observations'](probes, RODATA, asm))
