"""Exercise Clang's mnemonic-qualified arithmetic and cumulative FPSR.QC."""
from pathlib import Path
import runpy
import tempfile

wide = runpy.run_path(str(Path(__file__).with_name('arm64-widen.py')))
fx = wide['fx']
BAD = ['sqdmull.8h v0,v1,v2', 'sqdmlal2.4s v0,v1,v16[7]', 'sqrdmulh.2d v0,v1,v2',
       'sqdmlsl.2d v0,v1,v2[4]', 'saddw.4h v0,v1,v2', 'raddhn2.8b v0,v1,v2',
       'ssubl.4s v0,v1.4h,v2', 'smull.4s v0,v1,v2[8]', 'umlal.8h v0,v1,v2[0]',
       'subhn.4s v0,v1,v2', 'sabal.4s v0,v1,v2[1]', 'shll2.8h v0,v1,#7']


def generated(source, tokens):
    # Keep the Clang instruction bodies and use ELF directives for Linux QEMU.
    asm = fx['checked']('clang-19', '--target=arm64-apple-darwin', '-std=c99', '-O2',
                        '-ffreestanding', '-S', '-x', 'c', '-', '-o', '-', data=source).decode()
    for op in tokens:
        assert f'\t{op}\t' in asm, op
    body = [line.split(';')[0].strip() for line in asm.splitlines()]
    return '\n'.join(line for line in body if line and not line.startswith('.')) + '\n'


def widening():
    asm = generated(wide['SOURCE'] + b'''
int8x16_t pack(int8x8_t d, int16x8_t a, int16x8_t b) { return vraddhn_high_s16(d,a,b); }
uint16x8_t wrap(uint16x8_t d, uint8x16_t a, uint8x16_t b) { return vmlal_high_u8(d,a,b); }
''', ['sqdmlal2.4s', 'sqrdmulh.8h', 'raddhn2.16b', 'umlal2.8h'])
    for fn in ('mac', 'gain', 'pack', 'wrap', 'expand', 'shift'):
        yield 'bl _' + fn
    for bits, dest, small, last in [(16, '4s', '8h', 7), (32, '2d', '4s', 3)]:
        for op in ('sqdmull', 'sqdmlal', 'sqdmlsl', 'smull', 'umull', 'smlal', 'umlal',
                   'smlsl', 'umlsl', 'saddl', 'uaddl', 'ssubl', 'usubl', 'saddw', 'uaddw',
                   'ssubw', 'usubw', 'sabdl', 'uabdl', 'sabal', 'uabal'):
            for suffix in ('', '2'):
                yield f'{op}{suffix}.{dest} v0,v0,v2'
                if 'mul' in op or 'mla' in op or 'mls' in op:
                    yield f'{op}{suffix}.{dest} v0,v1,v0[{last}]'
        for op in ('sqdmulh', 'sqrdmulh'):
            yield f'{op}.{small} v0,v1,v0[{last}]'
            yield f'{op}.{small} v0,v1,v2'
        for op in ('addhn', 'raddhn', 'subhn', 'rsubhn'):
            yield f'{op}2.{small} v0,v0,v1'
        # MIN*MIN saturates the product even if the subsequent add cancels it.
        yield (f'mov w5,#{1 << (bits-1)}; dup v1.{small},w5; movi v0.16b,#255; '
               f'sqdmlal2.{dest} v0,v1,v1[{last}]; shll.{dest} v0,v0,#{bits}')
    yield asm


BAD_LANES = ['sadalp d0,v1.2s', 'uaddlp v0.1d,v1.4s', 'saddlp.8b v0,v1',
             'saddlv.2s d0,v1', 'sqadd.1d v0,v1,v2', 'sqneg.4h v0,v1.4h',
             'cmlo.8b v0,v1,#0', 'cmlt v0.2s,v1.2s,#1', 'cmle s0,s1,#0',
             'cmge v0.2d,v1.2d,v2.d[0]', 'uhsub.2d v0,v1,v2', 'uaba.8b v0,v1']


def lanes():
    asm = generated(b"""
#include <arm_neon.h>
int64x1_t pair(int64x1_t d,int32x2_t a){return vpadal_s32(d,a);}
uint64x1_t sum(uint32x2_t a){return vpaddl_u32(a);}
int16x8_t sat(int16x8_t a,int16x8_t b){return vqaddq_s16(a,b);}
int16x8_t half(int16x8_t a,int16x8_t b){return vhsubq_s16(a,b);}
uint32x4_t negmask(int32x4_t a){return vcltzq_s32(a);}
""", ['sadalp.1d', 'uaddlp.1d', 'sqadd.8h', 'shsub.8h', 'cmlt.4s'])
    for fn in ('pair', 'sum', 'sat', 'half', 'negmask'):
        yield 'bl _' + fn
    for op in ('saddlp', 'uaddlp', 'sadalp', 'uadalp'):
        yield f'{op} v0.1d,v0.2s'
        for shape in ('1d', '2d', '2s', '4s', '4h', '8h'):
            yield f'{op}.{shape} v0,v0'
    for op in ('saddlv', 'uaddlv'):
        yield f'{op}.16b h0,v0'
        yield f'{op}.4s d0,v0'
    for op in ('add', 'sub', 'sqadd', 'uqadd', 'sqsub', 'uqsub', 'addp'):
        for shape in ('8b', '8h', '4s', '2d'):
            yield f'{op}.{shape} v0,v1,v0'
    for op in ('neg', 'abs', 'sqneg', 'sqabs'):
        for shape in ('8b', '8h', '4s', '2d'):
            yield f'{op}.{shape} v0,v0'
    for op in ('sabd', 'uabd', 'saba', 'uaba', 'shadd', 'uhadd', 'srhadd', 'urhadd',
               'shsub', 'uhsub', 'smin', 'smax', 'umin', 'umax', 'sminp', 'smaxp',
               'uminp', 'umaxp'):
        yield f'{op}.8h v0,v0,v1'
    for op in ('cmlt', 'cmle', 'cmgt', 'cmge', 'cmeq'):
        yield f'{op} d0,d1,#0'
        yield f'{op} v0.8h,v1.8h,#0'
        yield f'{op}.4s v0,v0,#0'
    for op in ('cmlt', 'cmle', 'cmlo', 'cmls', 'cmhi', 'cmhs', 'cmtst'):
        yield f'{op} d0,d0,d1'
        yield f'{op}.8b v0,v1,v0'
    # Saturation must stick across subsequent wrapping and narrowing writes.
    yield 'sqneg.2d v0,v0; add.2d v0,v0,v0; shrn2.4s v0,v0,#32'
    yield 'sqrshrun2.8h v0,v0,#16; uqsub.8h v0,v0,v0'
    yield asm


def check(tmp, lower, cases, invalid):
    fx['reject_forms'](lower, invalid, wide['DATA'])
    *instructions, asm = cases()
    probes = []
    for ins in instructions:
        # Seed a different FPSR bit to catch accidental replacement of flags.
        probes.extend([wide['LOAD'] + 'mov x4,#16; msr fpsr,x4; ' + ins,
                       'mrs x4,fpsr; fmov d0,x4'])
    fx['verify'](tmp, True, lower, *fx['observations'](probes, wide['DATA'], asm))


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='arm64-arithmetic-') as folder:
        tmp = Path(folder)
        lower = fx['lower_driver'](tmp)
        check(tmp, lower, lanes, BAD_LANES)
        check(tmp, lower, widening, BAD)
