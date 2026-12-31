"""Check saturating arithmetic including 64-bit carry, borrow and sticky QC."""
from pathlib import Path
from tempfile import TemporaryDirectory

from arm32_vfp import check

INVALID = ('vqadd.i64 d0,d1,d2', 'vqsub.64 q0,q1', 'vqadd.f32 d0,d1,d2',
           'vqadd.s32 s0,s1,s2', 'vqsub.s64 q0,d1,d2', 'vqadd.u64 q0,q1,d2',
           'vqadd.s64 d0,d1,d2[0]', 'vqsub.s64 d0', 'vqadd.u16 q0,q1,q2,q3')


def cases():
    for width in (8, 16, 32, 64):
        top = 1 << (width-1)
        mask = 2*top - 1
        repeat = ((1 << 64) - 1) // mask
        for kind in ('s', 'u'):
            for op in ('vqadd', 'vqsub'):
                ins = f'{op}.{kind}{width}'
                for a, b in ((top, top), (top-1, 1), (top, 1), (top, mask),
                             (top-1, mask), (mask, mask), (mask, 1), (0, 1), (2, 1)):
                    x, y = a*repeat, b*repeat
                    yield 0xa0400013, f'{ins} d0,d1,d2', (0, x, y)
                    yield 0x08000002, f'{ins} d0,d1', (x, y, 0)
                    # Only the high D register can saturate. Observe both halves.
                    for tail in ('', '\nvmov d0,d1'):
                        yield 2, f'vmov d3,d2\nvmov.i8 d2,#0\n{ins} q0,q1' + tail, (1, x, y)


if __name__ == '__main__':
    with TemporaryDirectory(prefix='arm32-saturate-') as folder:
        check(Path(folder), cases, INVALID)
