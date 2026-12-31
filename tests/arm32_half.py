"""Compare IEEE and alternative half conversions with real Cortex-A15 code."""
from pathlib import Path
from tempfile import TemporaryDirectory

from arm32_vfp import check

INVALID = ('vcvtb.f16.f32 d0,s1', 'vcvtt.f32.f16 s0,d0', 'vcvtb.f16.f16 s0,s1',
           'vcvtb.f16.f32 s0,s1,#1', 'vcvtt.f32.f16 s0', 'vcvtb.f32.f16 s32,s0',
           'vcvtb.f16.f64 s0,d0', 'vcvtt.f64.f16 d0,s1', 'vcvt.f16.f32 q0,d1',
           'vcvt.f32.f16 d0,q1', 'vcvt.f32.f16 s0,s1', 'vcvt.f16.f32 d0,d1',
           'vcvt.f16.f32 d0,q0,#1', 'vcvtr.f16.f32 s0,s0')
HALVES = (0, 0x8000, 1, 0x83ff, 0x0400, 0x3c01, 0x7bff, 0x7c00, 0xfc00, 0x7d01, 0xfe42, 0xffff)
SINGLES = (0, 0x80000000, 1, 0x807fffff, 0x33000000, 0xb3000001, 0x33800000,
           0x387fe000, 0x38800000, 0x3f801000, 0xbf803000, 0x47000000, 0x477fe000,
           0x477ff000, 0x47800000, 0xc7ffe000, 0x47fff000, 0x48000000, 0xff800000,
           0x7f800000, 0xffc12345, 0x7f800001)


def cases():
    sentinel = 0x12345678abcdef01
    for controls in (0, 1 << 24, 1 << 25, 1 << 26):
        for index, value in enumerate(HALVES):
            src = value | (HALVES[-1-index] << 16)
            for op in ('vcvtb', 'vcvtt'):
                yield controls | 2, f'{op}.f32.f16 s1,s2', (sentinel, src, 0)
                yield controls, f'{op}.f32.f16 s0,s0', (src, 0, 0)
        for mode in range(4):
            flags = controls | (mode << 22) | 2
            for index, value in enumerate(SINGLES):
                op = 'vcvtt' if index % 2 else 'vcvtb'
                yield flags, f'{op}.f16.f32 s1,s2', (sentinel, value, 0)
                yield flags, f'{op}.f16.f32 s0,s0', (value, 0, 0)
            # Overlap the source with the destination and observe both halves of Q0.
            for i in range(0, len(HALVES), 4):
                raw = sum(x << (16 * j) for j, x in enumerate(HALVES[i:i+4]))
                for tail in ('', '\nvmov d0,d1'):
                    yield flags, 'vcvt.f32.f16 q0,d1' + tail, (sentinel, raw, 0)
            for i in range(0, len(SINGLES), 4):
                a, b, c, d = (SINGLES[(i+j) % len(SINGLES)] for j in range(4))
                yield flags, 'vcvt.f16.f32 d0,q0', (a | b << 32, c | d << 32, 0)


if __name__ == '__main__':
    with TemporaryDirectory(prefix='arm32-half-') as folder:
        check(Path(folder), cases, INVALID)
