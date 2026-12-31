"""Compare widening and doubling operations with implicit source registers."""
from pathlib import Path
from tempfile import TemporaryDirectory

from arm32_neon_narrow import CLEAR, FLAGS
from arm32_vfp import check

INVALID = ('vaddw.s8 d0,d1', 'vsubw.u16 q0,q1', 'vaddw.i32 q0,d1', 'vsubw.u64 q0,d1',
           'vaddl.s16 q0,d0', 'vshll.u32 q0,d1,0', 'vshll.s16 q0,d1,17',
           'vshll.i8 q0,d0,7', 'vshll.s16 q0,d0,=4', 'vqdmulh.s8 d0,d1',
           'vqrdmulh.u32 q0,q1', 'vqdmulh.s16 d0,d1[1]', 'vqrdmulh.s32 q0,d1',
           'vqdmlal.s16 q0,d1', 'vqdmull.s32 q0,d1')


def cases():
    values = (0x800180ff7fffffff, 0x8000000080000000, 0x789abcde01234567)
    for w in (8, 16, 32):
        for tail in ('', '\nvmov d0,d1'):
            for kind in ('s', 'u'):
                for src in ('d0', 'd1', 'd2'):
                    for op in ('vaddw', 'vsubw'):
                        yield FLAGS, f'{op}.{kind}{w} q0,{src}' + tail, values
                    for shift in (1, w-1, w):
                        yield FLAGS, f'vshll.{kind}{w} q0,{src},{shift}' + tail, values
            yield FLAGS, f'vshll.i{w} q0,d1,{w}' + tail, values
    for w in (16, 32):
        repeat = ((1 << 64)-1) // ((1 << w)-1)
        top = 1 << (w-1)
        for op in ('vqdmulh', 'vqrdmulh'):
            ins = f'{op}.s{w}'
            for a, b in ((top, top), (top, top-1), (top-1, top-1),
                         (1, top//2), (-1, top//2), (-1, top//2+1)):
                raw = (a*repeat, 1, b*repeat)
                yield FLAGS, f'{ins} d0,d2', raw
                yield FLAGS, f'{ins} d0,d0', raw
                for tail in ('', '\nvmov d0,d1'):
                    yield FLAGS, f'vmov d3,d2\n{ins} q0,q1' + tail, raw
            for clear in ('', CLEAR+'\n'):
                yield FLAGS, f'{ins} d0,d0\n{clear}{ins} d0,d1', (top*repeat, 1, 0)


if __name__ == '__main__':
    with TemporaryDirectory(prefix='arm32-widen-') as folder:
        check(Path(folder), cases, INVALID)
