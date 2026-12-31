"""BF16 pair dot products with and without extended BF16 arithmetic."""
from pathlib import Path
import random
import runpy
import tempfile

bf = runpy.run_path(str(Path(__file__).with_name('arm64-bfmlal.py')))
fx, ARCH = bf['fx'], bf['ARCH']
SOURCE = b'''
#include <arm_neon.h>
float32x4_t full(float32x4_t d, bfloat16x8_t a, bfloat16x8_t b) {
    return vbfdotq_f32(d, a, b);
}
float32x2_t narrow(float32x2_t d, bfloat16x4_t a, bfloat16x4_t b) {
    return vbfdot_f32(d, a, b);
}
float32x2_t indexed(float32x2_t d, bfloat16x4_t a, bfloat16x8_t b) {
    return vbfdot_laneq_f32(d, a, b, 2);
}
'''
# Half-ulp increments, an overflowing pair that cancels exactly with EBF,
# opposite signed zero, tiny products, and a low term below binary64 precision.
DATA = bf['DATA'] + '''
.section .rodata
.p2align 4
rounding:
.hword 0x3980,0,0x7f7f,0xff7f,0x8000,0x8000,0x3f80,0x0080
.hword 0x3980,0,0x4000,0x4000,0x3f80,0x3f80,0x3f80,0x0080
.word 0x3f800000,0,0x80000000,0xbf800000
boundary:
.hword 1,0,0x0080,0x0080,0x7f7f,0,0x3f80,0x3980
.hword 0x7f7f,0,0x3f00,0x3f00,0x4000,0,0x3f80,0x3980
.word 0,0,0,0xbf800000
.text
'''
# Reuse the same raw inputs under both FPCR.EBF settings.
rng = random.Random(0xBFD0)
DATA += '\n.section .rodata\n.p2align 4\nmixed:\n' + ''.join(
    '.word ' + ','.join(hex(rng.getrandbits(32)) for _ in range(4)) + '\n'
    for _ in range(3 * 32)) + '.text\n'
BAD = ['bfdot v0.2s,v1.8h,v2.8h', 'bfdot v0.4s,v1.8h,v2.4h',
       'bfdot v0.2d,v1.8h,v2.8h', 'bfdot v0.2s,v1.4h,v2.2h[4]',
       'bfdot v0.4s,v1.8h,v2.h[1]', 'bfdot v0.4s,v1.8h,v2.4h[0]',
       'bfdot v0.4s,v1.8h,v32.2h[1]', 'bfdot v0.4s,v1.8h',
       'bfdot v0.4s,v1.8h,v2.2h[-1]', 'bfdot.4s v0,v1,v2']


def compiled():
    asm = fx['checked'](*fx['CLANG'], '-ffreestanding', '-O3', '-S', '-x', 'c',
                        '-', '-o', '-', data=SOURCE).decode()
    for args in ('v0.4s, v1.8h, v2.8h', 'v0.2s, v1.4h, v2.4h', 'v0.2s, v1.4h, v2.2h[2]'):
        assert 'bfdot\t' + args in asm
    return asm


def probes():
    for ebf in (0, 8192):
        for name in ('pixels', 'ties', 'limits', 'special', 'rounding', 'boundary'):
            load = f'ldr q1,{name}; ldr q2,{name}+16; ldr q0,{name}+32; '
            for mode in (0, 1<<22, 2<<22, 3<<22, 1<<24, 1<<25):
                for func in (('full', 'narrow', 'indexed') if not mode else ('full',)):
                    yield (f'mov x4,#{mode}; add x4,x4,#{ebf}; msr fpcr,x4; '
                           'mov x4,#0x8000000; add x4,x4,#2; msr fpsr,x4; ' + load + 'bl ' + func)
                    yield 'mrs x4,fpsr; mrs x5,fpcr; fmov d0,x4; ins v0.d[1],x5'
        for i in range(32):
            yield (f'mov x4,#{(i % 4) << 22}; add x4,x4,#{ebf}; msr fpcr,x4; msr fpsr,xzr; '
                   f'ldr q1,mixed+{48*i}; ldr q2,mixed+{48*i+16}; ldr q0,mixed+{48*i+32}; '
                   'bl full')
            yield 'mrs x4,fpsr; fmov d0,x4'
        for shape, src in (('2s', '4h'), ('4s', '8h')):
            for lane in range(4):
                yield f'ldr q0,pixels; bfdot v0.{shape},v0.{src},v0.2h[{lane}]'
            yield f'ldr q0,pixels; ldr q31,pixels+16; bfdot v0.{shape},v0.{src},v31.2h[3]'
            yield f'ldr q0,pixels; ldr q1,pixels+16; bfdot v0.{shape},v1.{src},v0.{src}'


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='arm64-bfdot-') as folder:
        tmp = Path(folder)
        lower = fx['lower_driver'](tmp)
        fx['CLANG'].append('-march='+ARCH)
        fx['reject_forms'](lower, BAD, DATA)
        source, cases = fx['observations'](list(probes()), DATA, compiled())
        source = source.replace(b'.arch armv8-a', b'.arch ' + ARCH.encode())
        fx['verify'](tmp, True, lower, source, cases)
