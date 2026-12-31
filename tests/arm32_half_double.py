"""Compare direct AArch32 binary64/half conversions with Armv8 QEMU."""
from pathlib import Path
from tempfile import TemporaryDirectory

from arm32_half import HALVES
from arm32_vfp import check

INVALID = ('vcvtb.f16.f64 d0,d1', 'vcvtt.f64.f16 s0,s1', 'vcvtb.f16.f64 s1,s0',
           'vcvtt.f64.f16 d0,d1', 'vcvt.f16.f64 d0,q1', 'vcvt.f64.f16 q0,d1',
           'vcvtb.f16.f64 s0,d1,#1', '.fpu vfpv4\nvcvtb.f16.f64 s0,d1')
# Include adjacent doubles around a half-way value that would round to the
# same binary32, and values around both IEEE and alternative overflow.
TIE = 0x3ff0020000000000
DOUBLES = (0, 1 << 63, 1, 0x800fffffffffffff, 0x3e60000000000000,
           0x3e70000000000000, 0x3f0ffc0000000000, TIE-1, TIE, TIE+1,
           0xbff0060000000001, 0x40effe0000000000, 0x40f0000000000000,
           0xc0fffc0000000000, 0x40fffe0000000000, 0x4100000000000000,
           0xfff0000000000000, 0x7ff0000000000001, 0xfff8123456789abc)


def cases():
    for control in (0, 1 << 24, 1 << 25, 1 << 26):
        for i, half in enumerate(HALVES):
            raw = half | (HALVES[-1-i] << 16)
            yield control | 2, 'vcvtb.f64.f16 d0,s1', (raw << 32, 0, 0)
            yield control | 2, 'vcvtt.f64.f16 d0,s2', (0, raw, 0)
        for mode in range(4):
            flags = control | (mode << 22) | 2
            for i, value in enumerate(DOUBLES):
                op = 'vcvtt' if i % 2 else 'vcvtb'
                yield flags, f'{op}.f16.f64 s1,d0', (value, 0, 0)
                yield flags, f'{op}.f16.f64 s0,d1', (0x12345678abcdef01, value, 0)


if __name__ == '__main__':
    with TemporaryDirectory(prefix='arm32-half-double-') as folder:
        check(Path(folder), cases, INVALID, armv8=True)
