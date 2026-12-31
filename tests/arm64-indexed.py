"""Clang/QEMU comparisons for indexed arithmetic, variable shifts and lane I/O."""
from pathlib import Path
import runpy
import tempfile

arith = runpy.run_path(str(Path(__file__).with_name('arm64-arithmetic.py')))
fx = arith['fx']
BAD = ['fmla.1d v0,v1,v0[1]', 'fmul.s s0,s1,s2', 'fmla.s d0,d1,v2[0]',
       'fmls.2d v0,v1,v0[2]', 'fmul.4s v0,v1,v2[1<<2]', 'fmul.8b v0,v1,v2[1]',
       'SSHL V0.2S,V1.2S,V2.4S', 'UQRSHL D0,D1,S2', 'URSHL H0,H1,H2',
       'ld1 {v0.h}[1<<3],[x3]', 'st2.s {v0,v1}[2],[x3],#(1<<2)',
       'ld2.d {v0,v1}[1],[x3],w5']


def indexed():
    asm = arith['generated'](b'''
#include <arm_neon.h>
float32x4_t mac(float32x4_t a,float32x4_t b){return vfmaq_laneq_f32(a,b,a,3);}
float64x2_t scale(float64x2_t a){return vmulq_laneq_f64(a,a,1);}
''', ['fmla.4s', 'fmul.2d'])
    for op in ('sshl', 'ushl', 'srshl', 'urshl', 'sqshl', 'uqshl', 'sqrshl', 'uqrshl'):
        for shape in ('16B', '4H', '4S', '2D'):
            yield f'{op} V0.{shape},V1.{shape},V0.{shape}'
        yield f'mov x5,#0xffc0; fmov d0,x5; {op} D0,D1,D0'
        if 'q' in op:
            for k in 'BHS':
                yield f'{op} {k}0,{k}0,{k}0'
    yield 'fmov v0.4s,#1.5; fmov v1.4s,#-2.0; bl _mac'
    yield 'fmov v0.2d,#1.5; bl _scale'
    for op in ('fmul', 'fmla', 'fmls'):
        for shape in ('2s', '4s', '2d'):
            full, last = ('4s', 3) if shape.endswith('s') else ('2d', 1)
            setup = f'fmov v0.{full},#1.5; fmov v1.{full},#-2.0; '
            yield setup + f'{op}.{shape} v0,v1,v0[{last}]'
            yield setup + f'{op} v0.{shape},v0.{shape},v1.{shape[-1]}[{last}-1]'
            yield setup + f'{op}.{shape[-1]} {shape[-1]}0,{shape[-1]}1,v0[{last}]'
    for power, kind in enumerate('bhsd'):
        lane = f'(1<<{4-power})-1'
        step = f'(1<<{power+1})'
        # Preserve untouched lanes and expose the post-index delta in Q0.
        yield (f'adr x3,inputs; mov x5,x3; ld2.{kind} {{v31,v0}}[{lane}],[x3],#{step}; '
               'sub x3,x3,x5; ins v0.d[0],x3')
        yield (f'str q2,[sp,#-16]!; mov x3,sp; st2 {{v0.{kind},v1.{kind}}}[{lane}],[x3],#{step}; '
               'ldr q0,[sp],#16')
    yield 'dup.16b v0,v1[1+1<<2]'
    yield 'ins.b v0[1<<2*3],v1[1<<3]'
    yield asm


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='arm64-indexed-') as folder:
        tmp = Path(folder)
        lower = fx['lower_driver'](tmp)
        arith['check'](tmp, lower, indexed, BAD)
