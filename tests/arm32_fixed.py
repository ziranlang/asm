"""Compare both scalar fixed-point conversion directions with Cortex-A15."""
from pathlib import Path
from struct import pack
from tempfile import TemporaryDirectory

from arm32_vfp import check

INVALID = ('vcvt.f64.s16 d0,d0,#-1', 'vcvt.s16.f32 s0,s0,#33',
           'vcvt.s32.f32 s0,s0,#0', 'vcvt.f64.s32 d0,d0,#0',
           'vcvt.u16.f64 s0,s0,#4',
           'vcvt.f32.u16 d0,d0,#4', 'vcvt.s16.f32 s0,s0',
           'vcvtr.u32.f64 d0,d0,#2', 'vcvt.f64.f32 d0,s0,#1',
           'vcvt.f32.u16 s0,s0,r1', 'vcvt.u16.f32 q0,q0,#1')
# Clang silently discards a different source register or wraps the scale.
# GNU as rejects these, as does the lowerer.
GNU_INVALID = ('vcvt.f32.s16 s0,s2,#1', 'vcvt.f32.s32 s0,s2,#1', 'vcvt.u16.f64 d0,d0,#17',
               'vcvt.f64.u32 d0,d0,#33')


def cases():
    for w, fmt, reg in ((32, '<f', 's1'), (64, '<d', 'd0')):
        for bits in (16, 32):
            for kind in ('s', 'u'):
                fixed = kind + str(bits)
                for scale in ((0, 1, 16) if bits == 16 else (1, 17, 32)):
                    for i, x in enumerate((-1.75, -0.25, 1.5, 32768.75, 65536, 2**32,
                                           float('inf'), float('nan'))):
                        raw = int.from_bytes(pack(fmt, x / (1 << scale)), 'little')
                        value = raw if w == 64 else (raw << 32) | 0xa5a55a5a
                        yield (i % 4) << 22 | 2, f'vcvt.{fixed}.f{w} {reg},{reg},#{scale}', (value, 0, 0)
                    for i, raw in enumerate((0xdead8001, 0xffffffff, 0x01000001, 0x7fffffff)):
                        value = (0xdeadbeef << 32) | raw if w == 64 else (raw << 32) | 0xa5a55a5a
                        yield i << 22, f'vcvt.f{w}.{fixed} {reg},{reg},#{scale}', (value, 0, 0)
                for flags in (0, 1 << 24):
                    value = 1 if w == 64 else 1 << 32
                    yield flags, f'vcvt.{fixed}.f{w} {reg},{reg},#1', (value, 0, 0)


if __name__ == '__main__':
    with TemporaryDirectory(prefix='arm32-fixed-') as folder:
        check(Path(folder), cases, INVALID, GNU_INVALID)
