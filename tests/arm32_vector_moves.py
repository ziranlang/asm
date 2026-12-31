"""Check paired core/S transfers, aliases and both sides of NEON swaps."""
from pathlib import Path
from tempfile import TemporaryDirectory

from arm32_vfp import check

INVALID = ('vmov r1,r2,s1,s3', 'vmov s2,s1,r1,r2', 'vmov s31,s32,r1,r2',
           'vmov.f32 s1,s2,r1,r2', 'vmov d0,d1,r1,r2', 'vswp s0,s1',
           'vswp q0,d2', 'vswp q0,q16', 'vswp d0,d1,d2')
UNPREDICTABLE = ('vmov r1,r1,s1,s2', 'vswp d0,d0', 'vswp q1,q1')


def cases():
    initial = (0x0123456789abcdef, 0xfedcba9876543210, 0xface1234deadbeef)
    flags = 0xa8c00093
    for pair in ('s0,s1', 's1,s2', 's3,s4'):
        yield flags, f'vmov r1,r2,{pair}\nvmov d0,r1,r2', initial
    for pair in ('s1,s2', 's30,s31'):
        yield flags, (f'vmov r1,r2,d2\nvmov {pair},r2,r1\n'
                      f'vmov r1,r2,{pair}\nvmov d0,r1,r2'), initial
    for tail in ('', '\nvmov d0,d1'):
        yield flags, 'vmov r1,r2,d2\nvmov s1,s2,r1,r1' + tail, initial
        yield flags, 'vswp d0,d1' + tail, initial
    for reg in ('d0', 'd1', 'd30', 'd31'):
        yield flags, ('vmov d30,d2\nvmov d31,d0\nvswp.8 q0,q15\n'
                      f'vmov d0,{reg}'), initial


if __name__ == '__main__':
    with TemporaryDirectory(prefix='arm32-moves-') as folder:
        check(Path(folder), cases, INVALID, UNPREDICTABLE)
