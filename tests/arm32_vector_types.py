"""Exercise typed narrowing, interleaves, broadcasts and lane transfers."""
from pathlib import Path
from tempfile import TemporaryDirectory

from arm32_vfp import check

INVALID = ('vmovn.32 d0,q1', 'vmovn.p16 d0,q1', 'vshrn.s8 d0,q0,#1',
           'vrshrn.u16 d0,q0,#9', 'vshrn.s64 d0,q0,#0', 'vmovn.s16 d0,d1',
           'vzip.p32 d0,d1', 'vtrn.f64 q0,q1', 'vuzp.f16 d0,d1', 'vzip.s8 d0,q1',
           'vdup.64 q0,d1[0]', 'vdup d0,r0', 'vdup.8 d0,d1,2', 'vdup.p8 d0,d1[8]',
           'vmov.8 r0,d1[1]', 'vmov.i16 r0,d1[2]', 'vmov.s8 r0,d1,2',
           'vmov.16 d0,2,r1', 'vmov.p16 d0[4],r1')


def cases():
    initial = (0x800180ff7fffffff, 0xffffffffffffffff, 0x76543210fedcba98)
    flags = 0xa8c00013
    for w in (16, 32, 64):
        for kind in ('s', 'u'):
            for op in ('vmovn', 'vshrn', 'vrshrn'):
                for shift in (('',) if op == 'vmovn' else (',#1', f',#{w//2}')):
                    yield flags, f'{op}.{kind}{w} d0,q0{shift}', initial
    for op in ('vzip', 'vuzp', 'vtrn', 'vswp'):
        for suffix in ('p8', 'p16', 'i8', 's16', 'u32', 'f32'):
            for reg in ('d0', 'd2'):
                yield flags, f'{op}.{suffix} d0,d2\nvmov d0,{reg}', initial
            for reg in ('d0', 'd1', 'd2', 'd3'):
                yield flags, f'vmov d3,d0\n{op}.{suffix} q0,q1\nvmov d0,{reg}', initial
    for suffix, lane in (('p8', 7), ('p16', 3), ('f32', 1)):
        yield flags, f'vdup.{suffix} q0,d0[{lane}]', initial
        yield flags, f'vmov r1,r2,d2\nvdup.{suffix} d0,r1', initial
        yield flags, f'vmov r1,r2,d2\nvmov.{suffix} d0[{lane}],r1', initial
    for suffix in ('s8', 'u8', 's16', 'u16', '32'):
        yield flags, f'vmov.{suffix} r1,d2[0]\nvmov d0,r1,r1', initial


if __name__ == '__main__':
    with TemporaryDirectory(prefix='arm32-types-') as folder:
        check(Path(folder), cases, INVALID)
