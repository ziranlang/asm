"""Compare NEON pixel arithmetic and integer extrema with QEMU, C99 and ZX."""
import argparse
from pathlib import Path
import runpy
import tempfile

fixture = runpy.run_path(str(Path(__file__).with_name('arm64-fp-extra.py')))
SOURCE = b'''
#include <arm_neon.h>
uint8x16_t delta(uint8x16_t a, uint8x16_t b) { return vabdq_u8(a,b); }
uint8x16_t blend(uint8x16_t a, uint8x16_t b) { return vrhaddq_u8(a,b); }
uint16x8_t sad(uint16x8_t t, uint8x16_t a, uint8x16_t b) { return vabal_high_u8(t,a,b); }
int16x8_t collapse(int16x8_t a, int16x8_t b) { return vpmaxq_s16(a,b); }
int peak(int32x4_t a) { return __builtin_reduce_max(a); }
'''
# Opposite signed limits in each lane size, odd sums and underflowing differences.
DATA = '''
.section .rodata
.p2align 4
pixels:
.word 0x80000000,0x7fffffff,0x0080ff7f,0x80007fff
.word 0x7fffffff,0x80000000,0xff7f0080,0x7fff8000
.word 0xfffffffe,0x00000001,0xffff0000,0x10203040
.text
'''
BAD = ['shadd v0.2d,v1.2d,v2.2d', 'uhsub d0,d1,d2', 'srhadd v0.4s,v1.4s,v2.2s',
       'saba v0.2d,v1.2d,v2.2d', 'uabd b0,b1,b2', 'uabal2 v0.8h,v1.8b,v2.8b',
       'sabdl v0.4s,v1.8h,v2.8h', 'sabal v0.8h,v1.8b,v2.4h', 'sminv s0,v1.2s',
       'umaxv d0,v1.2d', 'smaxv h0,v1.16b', 'uminp v0.2d,v1.2d,v2.2d',
       'smaxp v0.8b,v1.8b,v2.16b', 'umaxp s0,v1.2s']


def workload():
    asm = fixture['checked'](*fixture['CLANG'], '-O3', '-ffreestanding', '-S', '-x', 'c',
                             '-', '-o', '-', data=SOURCE).decode()
    for op in ('uabd', 'urhadd', 'uabal2', 'smaxp', 'smaxv'):
        if f'\t{op}\t' not in asm:
            raise RuntimeError(f'Clang no longer emits {op}')
    load = 'ldr q0,pixels; ldr q1,pixels+16; '
    accum = 'ldr q0,pixels+32; ldr q1,pixels; ldr q2,pixels+16; '
    probes = [load + 'bl ' + fn for fn in ('delta', 'blend', 'collapse', 'peak')]
    probes.append(accum + 'bl sad')
    for shape in ('8b', '16b', '4h', '8h', '2s', '4s'):
        for sign in ('s', 'u'):
            for op in ('abd', 'aba', 'hadd', 'rhadd', 'hsub', 'minp', 'maxp'):
                probes.append(load + f'{sign}{op} v0.{shape},v0.{shape},v1.{shape}')
            if shape != '2s':
                for op in ('minv', 'maxv'):
                    probes.append(load + f'{sign}{op} {shape[-1]}0,v0.{shape}')
    for dst, low, high in [('8h', '8b', '16b'), ('4s', '4h', '8h'), ('2d', '2s', '4s')]:
        for op in ('sabdl', 'uabdl', 'sabal', 'uabal'):
            probes.append(accum + f'{op} v0.{dst},v1.{low},v2.{low}')
            probes.append(load + f'{op}2 v0.{dst},v1.{high},v0.{high}')
    return fixture['observations'](probes, DATA, asm)


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--module-only', action='store_true')
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='arm64-neon-integer-') as folder:
        tmp = Path(folder)
        lower = fixture['lower_driver'](tmp)
        fixture['reject_forms'](lower, BAD, DATA)
        fixture['verify'](tmp, not args.module_only, lower, *workload())
