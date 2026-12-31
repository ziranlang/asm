"""Test VFPv4 controlled conversions and Armv8 AArch32 explicit rounding."""
from pathlib import Path
from struct import pack
from tempfile import TemporaryDirectory

from arm32_neon_float import lanes
from arm32_vfp import check

INVALID = ('vrinta.f32 s0,d1', 'vrintz.f64 q0,q1', 'vrintr.f32 d0,d1',
           'vrintp.f32.f64 s0,d1', 'vrintm.i32 d0,d1', 'vrintx.f32 s0,s1,s2',
           'vcvta.f32.s32 d0,d1', 'vcvtm.s32.f64 d0,d1', 'vcvtn.u32.f32 q0,d1',
           'vcvtp.u32.f32 s0,s1,#1', 'vcvtm.s32.f32 d0,s1')


def inputs(width):
    code = '<f' if width == 32 else '<d'
    for x in (-2.5, 1.5, -0.5, 0.5, -0.125, 1.75, 2**31, 2**32, float('inf')):
        yield int.from_bytes(pack(code, x), 'little')
    inf = 0x7f800000 if width == 32 else 0x7ff0000000000000
    yield inf + 123
    yield inf + (1 << (22 if width == 32 else 51)) + 7
    yield 1
    yield 1 << (width - 1)


def controlled():
    for w, src in ((32, 's2'), (64, 'd1')):
        for i, x in enumerate(inputs(w)):
            for mode in range(4):
                sign = 's' if i % 2 == 0 else 'u'
                yield mode << 22 | 2, f'vcvtr.{sign}32.f{w} s0,{src}', (0, x, 0)


def explicit():
    for w, regs in ((32, 's0,s2'), (64, 'd0,d1')):
        for i, x in enumerate(inputs(w)):
            flags = (i % 4) << 22 | 2
            for mode in 'anpmzrx':
                yield flags, f'vrint{mode}.f{w} {regs}', (0, x, 0)
            for mode in 'anpm':
                for kind in ('s', 'u'):
                    yield flags, f'vcvt{mode}.{kind}32.f{w} s0,{regs[3:]}', (0, x, 0)
    for i, x in enumerate(inputs(32)):
        values = (lanes(x, x ^ 0x80000000), 0, 0)
        for mode in 'anpmzx':
            yield 0x00800002, f'vrint{mode}.f32.f32 d0,d0', values
        for mode in 'anpm':
            kind = 'u' if i % 2 else 's'
            yield 0x00400000, f'vcvt{mode}.{kind}32.f32 q0,q0', values


if __name__ == '__main__':
    with TemporaryDirectory(prefix='arm32-round-') as folder:
        check(Path(folder), controlled)
        check(Path(folder), explicit, INVALID, armv8=True)
