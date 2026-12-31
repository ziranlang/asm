"""Check every NEON estimate bin plus exceptional values and FPSCR."""
from pathlib import Path
from subprocess import run
from tempfile import TemporaryDirectory

from arm32_neon_float import lanes
from arm32_vfp import CLANG, check

SOURCE = b'''
#include <arm_neon.h>
float32x2_t inverse(float32x2_t x) {return vrecpe_f32(x);}
float32x2_t root(float32x2_t x) {return vrsqrte_f32(x);}
uint32x2_t fixed(uint32x2_t x) {return vrecpe_u32(x);}
uint32x2_t fixedroot(uint32x2_t x) {return vrsqrte_u32(x);}
float32x2_t refine(float32x2_t x) {
    float32x2_t y = vrecpe_f32(x);
    return vmul_f32(y, vrecps_f32(x,y));
}
'''
INVALID = ('vrecpe.f64 d0,d1', 'vrsqrte.f32 s0,s1', 'vrecpe.s32 q0,q1',
           'vrsqrte.u16 d0,d1', 'vrecpe.u32 d0,q1', 'vrsqrte.f32 q0,d1',
           'vrecpe.f32 d0,d1,d2', 'vrsqrte.u32 d0', 'vrecpe.32 q0,q1')


def functions(mode):
    text = run([*CLANG, '-m' + mode, '-O2', '-ffreestanding', '-fno-addrsig',
                '-S', '-x', 'c', '-', '-o', '-'], input=SOURCE, stdout=-1, check=True).stdout
    for op in (b'vrecpe.f32', b'vrsqrte.f32', b'vrecpe.u32', b'vrsqrte.u32', b'vrecps.f32'):
        assert op in text, op
    return text


def cases():
    special = [0, 0x80000000, 1, 0x807fffff, 0x00800000, 0x80800000,
               0x7f800000, 0xff800000, 0xff800001, 0x7fc00123, 0x3f800000, 0xbf800000,
               0x7f7fffff, 0xfe800000, 0x7e7fffff, 0x7e800000, 0x3fffffff, 0x40000000,
               0x7fffffff, 0x80000001, 0x80800001, 0xffffffff]
    for name in ('inverse', 'root', 'fixed', 'fixedroot', 'refine'):
        for lo, hi in zip(special[::2], special[1::2]):
            yield 0x08c00010, 'bl ' + name, (lanes(lo, hi), 0, 0)
    for op in ('vrecpe', 'vrsqrte'):
        # Both exponent parities, with opposite ends of each mantissa bin.
        for i in range(256):
            x = i << 15
            yield 0, op + '.f32 d0,d1', (0, lanes(0x3f800000+x, 0x40007fff+x), 0)
        for i in range(0, 512, 2):
            x = i << 23
            yield 0, op + '.u32 d0,d0', (lanes(x, x+0xffffff), 0, 0)
        for kind in ('u32', 'f32'):
            yield 0, f'{op}.{kind} q0,q0\nvmov d0,d1', (0, lanes(0x40800000, 0xf0000000), 0)


if __name__ == '__main__':
    with TemporaryDirectory(prefix='arm32-estimate-') as folder:
        check(Path(folder), cases, INVALID, functions=functions)
