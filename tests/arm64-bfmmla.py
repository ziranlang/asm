"""BFMMLA row/column layout, ordered pair rounding and overlapping inputs."""
from pathlib import Path
import runpy
import struct
import tempfile

bf = runpy.run_path(str(Path(__file__).with_name('arm64-bfdot.py')))
fx, ARCH = bf['fx'], bf['ARCH']
SOURCE = b'''
#include <arm_neon.h>
float32x4_t tile(float32x4_t d, bfloat16x8_t a, bfloat16x8_t b) {
    return vbfmmlaq_f32(d, a, b);
}
'''
# (1 - 1) + 2^-24 differs from (1 + 2^-24) - 1 under both rounding models.
DATA = bf['DATA'] + '''
.section .rodata
.p2align 4
ordered:
.hword 0xbf80,0,0x3980,0,0xbf80,0,0x3980,0
.hword 0x3f80,0,0x3980,0,0x3f80,0,0x3980,0
.word 0x3f800000,0x3f800000,0x3f800000,0x3f800000
.text
'''
BAD = ['bfmmla v0.2s,v1.4h,v2.4h', 'bfmmla v0.4s,v1.4h,v2.8h',
       'bfmmla v0.4s,v1.8h,v2.4h', 'bfmmla v0.4s,v1.8h,v2.2h[0]',
       'bfmmla v0.2d,v1.8h,v2.8h', 'bfmmla v0.4s,v1.16b,v2.16b',
       'bfmmla v0.4s,v1.8h', 'bfmmla v0.4s,v1.8h,v2.8h,v3.8h',
       'bfmmla v0.4s,v1.8h,v32.8h', 'bfmmla.4s v0,v1,v2']


def tile(name):
    return f'ldr q1,{name}; ldr q2,{name}+16; ldr q0,{name}+32; bl tile'


def probes():
    for ebf in (0, 8192):
        yield f'mov x4,#{ebf}; msr fpcr,x4; ' + tile('pixels')
        yield tile('ordered')
    for ebf in (0, 8192):
        for mode in (0, 1<<22, 2<<22, 3<<22, 1<<24, 1<<25):
            for name in ('ties', 'limits', 'special', 'rounding', 'boundary', 'ordered'):
                yield (f'mov x4,#{mode}; add x4,x4,#{ebf}; msr fpcr,x4; '
                       'mov x4,#0x8000000; add x4,x4,#2; msr fpsr,x4; ' + tile(name))
                yield 'mrs x4,fpsr; mrs x5,fpcr; fmov d0,x4; ins v0.d[1],x5'
        for i in range(32):
            yield (f'mov x4,#{ebf}; msr fpcr,x4; ldr q1,mixed+{48*i}; '
                   f'ldr q2,mixed+{48*i+16}; ldr q0,mixed+{48*i+32}; bl tile')
        for x, y in ((0, 31), (31, 0), (31, 31), (0, 0)):
            yield f'ldr q0,pixels; ldr q31,pixels+16; bfmmla v0.4s,v{x}.8h,v{y}.8h'


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='arm64-bfmmla-') as folder:
        tmp = Path(folder)
        lower = fx['lower_driver'](tmp)
        fx['CLANG'].append('-march='+ARCH)
        fx['reject_forms'](lower, BAD, DATA)
        asm = fx['checked'](*fx['CLANG'], '-ffreestanding', '-O3', '-S', '-x', 'c',
                            '-', '-o', '-', data=SOURCE).decode()
        assert 'bfmmla\tv0.4s, v1.8h, v2.8h' in asm
        source, cases = fx['observations'](list(probes()), DATA, asm)
        source = source.replace(b'.arch armv8-a', b'.arch ' + ARCH.encode())
        fx['verify'](tmp, True, lower, source, cases)
        raw = fx['checked']('qemu-aarch64', tmp / 'native')
        for i, expected in enumerate([(24, 9, 79, 26), (2**-24,)*4] * 2):
            off = 18*i
            actual = struct.unpack('<4f', raw[off:off+8] + raw[off+9:off+17])
            assert actual == expected, (i, actual, expected)
