"""Compare packed RGBA16F and signed RGB12.4 conversions with AArch64 QEMU."""
from pathlib import Path
import runpy
import struct
import tempfile

fx = runpy.run_path(str(Path(__file__).with_name('arm64-fp-extra.py')))
SOURCE = b'''
#include <arm_neon.h>
// Half-float channels are in byte units. Round ties to even, then clamp to 255.
static inline uint8x8_t byte_channel(float16x8_t v) {
    return vqmovn_u16(vcvtnq_u16_f16(v));
}
void bgra(const float16_t *p, uint8_t *d, unsigned n) {
    while (n>=8) {
        float16x8x4_t a=vld4q_f16(p);
        uint8x8x4_t b={{byte_channel(a.val[2]),byte_channel(a.val[1]),
                       byte_channel(a.val[0]),byte_channel(a.val[3])}};
        vst4_u8(d,b);
        p+=32; d+=32; n-=8;
    }
    while (n--) {
        float16x8x4_t a=vld4q_dup_f16(p);
        uint8x8x4_t b={{byte_channel(a.val[2]),byte_channel(a.val[1]),
                       byte_channel(a.val[0]),byte_channel(a.val[3])}};
        vst4_lane_u8(d,b,0);
        p+=4; d+=4;
    }
}
// Signed fixed-point linear RGB to opaque BGRA, four fractional bits.
void fixed(const int16_t *p, uint8_t *d, unsigned n) {
    while (n>=8) {
        int16x8x3_t a=vld3q_s16(p);
        uint8x8x4_t b={{vqrshrun_n_s16(a.val[2],4),vqrshrun_n_s16(a.val[1],4),
                       vqrshrun_n_s16(a.val[0],4),vdup_n_u8(255)}};
        vst4_u8(d,b);
        p+=24; d+=32; n-=8;
    }
    while (n--) {
        int16x8x3_t a=vld3q_dup_s16(p);
        uint8x8x4_t b={{vqrshrun_n_s16(a.val[2],4),vqrshrun_n_s16(a.val[1],4),
                       vqrshrun_n_s16(a.val[0],4),vdup_n_u8(255)}};
        vst4_lane_u8(d,b,0);
        p+=3; d+=4;
    }
}
'''


def compiled():
    raw = fx['checked']('clang-19', '--target=arm64-apple-darwin', '-std=c99',
                        '-ffreestanding', '-O2', '-fno-unroll-loops', '-S', '-x', 'c',
                        '-', '-o', '-', data=SOURCE)
    lines = [line.split(';')[0].strip() for line in raw.decode().splitlines()]
    return '\n'.join(line for line in lines if line and not line.startswith('.')) + '\n'


def half(value):
    return int.from_bytes(struct.pack('<e', value), 'little')


# Start with exact, in-range values before introducing IXC, QC, then IOC.
HALF = [half(x) for x in (1, 127, 254, 255, 0.5, 1.5, 2.5, 254.5, 255.5, 256,
                          65504, -0.5, -1, -0.0, float('inf'), float('-inf'))]
HALF += [0x7e42, 0x7c01, 1, 0x8001]
FIXED = [0, 16, 4080, 7, 8, 9, -8, -9, -32768, 4071, 4072, 4087, 4088, 32767]


def samples(label, words):
    return (f'.p2align 4\n{label}:\n.short 0\n' +
            ''.join('.short ' + ','.join(map(str, words)) + '\n' for _ in range(5)))


RODATA = ('\n.section .rodata\n' + samples('halves', HALF) + samples('linear', FIXED) +
          '.p2align 4\nfloats:\n.word 0x3fc00000,0x437f8000,0xbf800000,0x7fc00042\n.text\n')
BAD = ['fcvtnu.8b v0,v1', 'fcvtas.1d v0,v1', 'fcvtzu.4s v0,v1,#33',
       'fcvtns.4s v0,v1,#1', 'fcvtmu.4s v0,v1.4s', 'fcvtpu.4s w0,v1',
       'fcvtzu.4s v0,v1[0]', 'scvtf.2s v0,v1,#0', 'ucvtf.2d v0,x1',
       'sqrshrun.8b v0,v1,#9', 'st4.b {v0-v3}[16],[x1]', 'ld4r.4s {v0-v3},[x0],#64']


def probes():
    for fn, label in [('bgra', 'halves'), ('fixed', 'linear')]:
        for count in (0, 1, 2, 3, 7, 8, 9, 15, 16, 17):
            # Halfword-aligned input, byte-aligned output, guards on both sides.
            yield (f'sub sp,sp,#80; movi v0.16b,#165; stp q0,q0,[sp]; stp q0,q0,[sp,#32]; '
                   f'str q0,[sp,#64]; adr x0,{label}; add x0,x0,#2; add x1,sp,#3; '
                   f'mov w2,#{count}; mov x4,#2; msr fpsr,x4; bl _{fn}; mrs x4,fpsr; fmov d0,x4')
            for offset in range(0, 80, 16):
                yield f'ldr q0,[sp,#{offset}]' + ('; add sp,sp,#80' if offset == 64 else '')
    for op in ('fcvtnu', 'fcvtns', 'fcvtau', 'fcvtas', 'fcvtpu', 'fcvtps',
               'fcvtmu', 'fcvtms', 'fcvtzu', 'fcvtzs'):
        yield f'msr fpsr,xzr; ldr q0,floats; {op}.4s v0,v0; uqxtn.4h v0,v0'
        yield 'mrs x4,fpsr; fmov d0,x4'
    for op in ('scvtf', 'ucvtf'):
        yield f'ldr q0,floats; {op}.4s v0,v0,#8; fcvtzu.4s v0,v0,#8'


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='arm64-rgba16-') as folder:
        tmp = Path(folder)
        lower = fx['lower_driver'](tmp)
        fx['reject_forms'](lower, BAD, RODATA)
        asm = compiled()
        for op in ('ld4.8h', 'ld4r.8h', 'fcvtnu.8h', 'uqxtn.8b', 'ld3.8h',
                   'ld3r.8h', 'sqrshrun.8b', 'st4.8b', 'st4.b'):
            assert op + '\t' in asm, op
        source, cases = fx['observations'](list(probes()), RODATA, asm)
        source = source.replace(b'.arch armv8-a', b'.arch armv8.2-a+fp16')
        fx['verify'](tmp, True, lower, source, cases)
