"""Compare overlapping narrowing shifts and the complete cumulative FPSCR."""
from pathlib import Path
from tempfile import TemporaryDirectory

from arm32_vfp import check

INVALID = ('vqshrn.s16 d0,q0,0', 'vqrshrn.u32 d1,q0,17', 'vqshrun.s64 d0,q0,33',
           'vqrshrun.s16 d1,q0,-1', 'vqrshrn.s32 d0,q0,=1', 'vqshrn.u16 d0,q0,r1',
           'vqshrun.u32 d0,q0,1', 'vqrshrun.s8 d0,q0,1', 'vqshrn.i64 d0,q0,32',
           'vqrshrn.s32 d0,d1,1', 'vqshrn.s16 q1,q0,1', 'vqshrn.s16 d0,q0[1]')
FLAGS = 0xa0400013
CLEAR = 'vmrs r2,fpscr\nbic r2,r2,#0x08000000\nvmsr fpscr,r2'


def cases():
    for w in (16, 32, 64):
        mask = (1 << w) - 1
        for kind, suffix in (('s', 'n'), ('u', 'n'), ('s', 'un')):
            low = -(1 << (w//2-1)) if kind == 's' and suffix == 'n' else 0
            high = low + (1 << (w//2)) - 1
            for rounding in ('', 'r'):
                op = f'vq{rounding}shr{suffix}.{kind}{w}'
                for shift in (1, w//2-1, w//2):
                    bias = 1 << (shift-1) if rounding else 0
                    lower = (low << shift) - bias
                    upper = ((high+1) << shift) - bias
                    # Only one lane varies, so clipping elsewhere cannot hide QC.
                    for i, value in enumerate((lower-1, lower, upper-1, upper, -1,
                                               1 << (w-1), (1 << (w-1))-1, mask)):
                        lane = i % (128//w)
                        raw = (value & mask) << (w*lane)
                        inputs = (raw & ((1 << 64)-1), raw >> 64, 0)
                        dst = i % 2
                        tail = '\nvmov d0,d1' if dst else ''
                        yield FLAGS, f'{op} d{dst},q0,{shift}{tail}', inputs
                # Force saturation, follow it with an exact operation, then
                # clear only QC and verify that subsequent saturation sets it again.
                clip = f'{op} d1,q0,#1'
                exact = f'vmov.i8 q0,#0\n{op} d0,q0,#1'
                for tail in ('', '\n'+CLEAR, '\n'+CLEAR+'\nvmov d1,d2\n'+clip):
                    yield FLAGS, f'{clip}\n{exact}{tail}', (0, 1 << 63, 1 << 63)
                yield FLAGS | (1 << 27), CLEAR+'\n'+exact, (0, 0, 0)


if __name__ == '__main__':
    with TemporaryDirectory(prefix='arm32-narrow-') as folder:
        check(Path(folder), cases, INVALID)
