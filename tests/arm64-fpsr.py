"""Compare sticky FPSR.QC, NZCV and complete SIMD results with Linux AArch64."""
from pathlib import Path
import runpy
import tempfile

fx = runpy.run_path(str(Path(__file__).with_name('arm64-fp-extra.py')))
QC = 1 << 27
CLEAR = 'msr fpsr,xzr; '
MIN = 'mov w5,#32768; dup v1.8h,w5; '
ONE = 'mov w5,#1; dup v1.8h,w5; '
MAX = 'mov w6,#0x7fffffff; dup v0.4s,w6; '
SAT = MIN + 'sqdmull v0.4s,v1.4h,v1.4h'
SAFE = ONE + 'sqdmull v0.4s,v1.4h,v1.4h'
BAD = ['mrs w0,fpsr', 'mrs sp,fpsr', 'msr fpsr,w0', 'msr fpsr,sp', 'msr fpsr,#1']


def cases():
    # Successive instructions share FPSR. The observer itself uses only integer
    # instructions, so reading the register twice must not clear the flag.
    yield CLEAR + SAFE, 0
    yield SAT, QC
    yield SAFE, QC
    yield 'mrs xzr,fpsr; movi v0.16b,#0', QC
    yield 'msr FPSR,xzr', 0
    yield 'mov x5,#-1; msr fpsr,x5', QC | 0xf000009f
    yield 'mov x5,#0xc0000000; msr fpsr,x5; ' + SAT, QC | 0xc0000000
    yield 'mov x5,#0x91; msr fpsr,x5; ' + SAT, QC | 0x91
    yield 'mov x5,#0x91; msr fpsr,x5; ' + SAFE, 0x91
    yield 'mov x5,#0x8000000; msr fpsr,x5; ' + SAFE, QC
    # Only one high lane saturates. The low-half operation must ignore it.
    setup = ONE + 'mov w5,#32768; ins v1.h[7],w5; '
    yield CLEAR + setup + 'sqdmull v0.4s,v1.4h,v1.4h', 0
    yield setup + 'sqdmull2 v0.4s,v1.8h,v1.8h', QC
    # Saturated product, in-range final sum, and the converse.
    yield CLEAR + MIN + 'movi v0.16b,#255; sqdmlal v0.4s,v1.4h,v1.h[0]', QC
    yield CLEAR + MAX + ONE + 'sqdmlal2 v0.4s,v1.8h,v1.h[7]', QC
    yield CLEAR + ONE + 'mov w6,#0x80000000; fmov s0,w6; sqdmlsl s0,h1,h1', QC
    yield CLEAR + ONE + 'mov w6,#0x7fffffff; sub w6,w6,#2; fmov s0,w6; sqdmlal s0,h1,h1', 0
    # Exercise 64-bit limits without relying on a wider host integer type.
    yield CLEAR + 'mov w6,#0x80000000; fmov s1,w6; sqdmull d0,s1,s1', QC
    yield CLEAR + 'mov x6,#0x7fffffffffffffff; fmov d0,x6; ' + \
        'mov w6,#1; fmov s1,w6; sqdmlal d0,s1,s1', QC
    yield CLEAR + 'mov x6,#-1; fmov d1,x6; uqrshrn s0,d1,#32', QC
    yield CLEAR + 'mov x6,#-1; fmov d1,x6; sqshl d0,d1,#63', 0
    yield CLEAR + 'mov x6,#-2; fmov d1,x6; sqshl d0,d1,#63', QC
    for op in ('sqdmulh', 'sqrdmulh'):
        for operand in ('v1.8h', 'v1.h[7]'):
            yield CLEAR + MIN + f'{op} v0.8h,v1.8h,{operand}', QC
            yield CLEAR + ONE + f'{op} v0.8h,v1.8h,{operand}', 0
    # Exact endpoints do not set QC. Each pair below differs by one input step.
    for op, edge, outside, rhs in [('sqadd', 126, 127, 1), ('uqadd', 254, 255, 1),
                                   ('sqsub', 129, 128, 1), ('uqsub', 1, 0, 1)]:
        for a, status in ((edge, 0), (outside, QC)):
            yield CLEAR + f'movi v0.16b,#{a}; movi v1.16b,#{rhs}; {op} v0.16b,v0.16b,v1.16b', status
    for op in ('sqabs', 'sqneg'):
        yield CLEAR + f'movi v0.8b,#128; {op} v0.8b,v0.8b', QC
        yield CLEAR + f'movi v0.8b,#129; {op} v0.8b,v0.8b', 0
    for op, edge, outside in [('sqshl', 192, 191), ('uqshl', 127, 128), ('sqshlu', 127, 255)]:
        for value, status in ((edge, 0), (outside, QC)):
            yield CLEAR + f'movi v0.8b,#{value}; {op} v0.8b,v0.8b,#1', status
    yield CLEAR + 'movi v0.8b,#0; movi v1.8b,#127; uqrshl v0.8b,v0.8b,v1.8b', 0
    yield CLEAR + 'movi v0.8b,#1; movi v1.8b,#127; sqrshl v0.8b,v0.8b,v1.8b', QC
    for op, edge, outside in [('sqxtn', -128, -129), ('uqxtn', 255, 256), ('sqxtun', 0, -1),
                              ('sqrshrn', 254, 255), ('uqrshrn', 510, 511), ('sqrshrun', -1, -2)]:
        shift = ',#1' if 'shr' in op else ''
        for value, status in ((edge, 0), (outside, QC)):
            yield CLEAR + f'mov w5,#{value}; dup v1.8h,w5; {op}2 v0.16b,v1.8h{shift}', status


def main(tmp):
    lower = fx['lower_driver'](tmp)
    fx['reject_forms'](lower, BAD, '')
    probes, wanted = [], []
    for code, fpsr in cases():
        probes.append('mov x4,#0xb0000000; msr nzcv,x4; ' + code)
        probes.append('mrs x5,FPSR; fmov d0,x5')
        wanted.append(fpsr)
    source, probes = fx['observations'](probes, '', '')
    fx['verify'](tmp, True, lower, source, probes)
    output = fx['checked']('qemu-aarch64', tmp / 'native')
    for i, status in enumerate(wanted):
        sample = output[36*i:36*i+36]
        actual = int.from_bytes(sample[18:26], 'little')
        if actual != status or sample[8] != 11:
            raise RuntimeError(f'{probes[2*i]}: FPSR {actual:#x} vs {status:#x}, NZCV {sample[8]}')
    print(f'{len(wanted)} FPSR transitions matched the expected sticky flag and exception bits')


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='arm64-fpsr-') as folder:
        main(Path(folder))
