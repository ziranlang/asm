"""Differential NEON lane permutation and integer register transfers."""
from pathlib import Path
import runpy
import tempfile

arith = runpy.run_path(str(Path(__file__).with_name('arm64-arithmetic.py')))
fx = arith['fx']
BAD = ['mov.b w0,v1[3]', 'mov.h w0,v1[3]', 'mov.8h v0,v1[3]', 'dup.1d v0,x1',
       'ins.s v0[4],w1', 'dup.4h v0,v1[8]', 'smov.s w0,v1[0]', 'umov.h x0,v1[2]',
       'fmov v0.d[0],x1', 'fmov.d w0,v1[1]', 'ins.h v0[1],v2.s[2]',
       'mov v0.8h,v1.h[3]', 'dup.d d0,v1[1]', 'mov.16b v0,v1.16b',
       'mov v0.1d,d1', 'mov v0.1d,v1.d[0]', 'mov.d d0,v1[1]', 'dup d0,x1',
       'dup v0.1d,v1.d[1]', 'mov.1d v0,d1']


def copies():
    asm = arith['generated'](b'''
#include <arm_neon.h>
int16x8_t broadcast(int16x8_t a){return vdupq_laneq_s16(a,7);}
uint32x4_t insert(uint32x4_t a,uint32x4_t b){return vcopyq_laneq_u32(a,1,b,3);}
''', ['dup.8h'])
    yield 'bl _broadcast'
    yield 'bl _insert'
    for kind, count in zip('bhsd', (16, 8, 4, 2)):
        gpr = 'x5' if kind == 'd' else 'w5'
        for width in (count, count // 2):
            shape = f'{width}{kind}'
            yield f'mov.{shape} v0,v1'
            yield f'mov v0.{shape},v1.{shape}'
            if width > 1:
                yield f'dup.{shape} v0,v0[{count-1}]'
                yield f'mov x5,#-42; dup.{shape} v0,{gpr}'
        for op in ('mov', 'ins'):
            yield f'{op}.{kind} v0[0],v0[{count-1}]'
            yield f'mov x5,#0x1234; {op}.{kind} v0[{count-1}],{gpr}'
        yield f'umov.{kind} {gpr},v0[{count-1}]; fmov d0,x5'
        if kind != 'd':
            yield f'smov.{kind} x5,v0[{count-1}]; fmov d0,x5'
    yield 'mov x5,#-42; fmov v0.d[1],x5'
    yield 'fmov x5,v0.d[1]; fmov d0,x5'
    yield 'fmov.d x5,v1[1]; fmov.d v0[1],x5'
    yield 'ins v0.h[1+2],v0.h[7-1]'
    yield 'DUP.4S V0,V0[3]'
    yield 'mov d0,v0.d[1]'
    yield 'dup d0,v0.d[1]'
    yield asm


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='arm64-lanes-') as folder:
        tmp = Path(folder)
        lower = fx['lower_driver'](tmp)
        arith['check'](tmp, lower, copies, BAD)
