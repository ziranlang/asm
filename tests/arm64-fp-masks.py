"""Test FP comparison masks and ordered NaN exceptions at all NEON widths."""
from pathlib import Path
import runpy
import tempfile

fx = runpy.run_path(str(Path(__file__).with_name('arm64-fp-extra.py')))
FUNCTIONS = b'''
#include <arm_neon.h>
uint32x4_t negative(float32x4_t x) { return vcltzq_f32(x); }
uint64x2_t magnitude(float64x2_t x, float64x2_t y) { return vcageq_f64(x, y); }
'''
BAD = ['fcmlt v0.4s,v1.4s,#1.0', 'fcmeq s0,s1,#-0.0', 'facgt s0,s1,#0.0',
       'facle v0.4s,v1.4s,#0', 'fcmeq v0.2d,v1.2d,v2.d[0]', 'fcmle.1d v0,v1,v2',
       'facge v0.4s,v1.2s,v2.4s', 'fcmgt.4s v0,v1.4s,v2', 'fcmlt d0,d1,s2',
       'fcmeq v0.8b,v1.8b,v2.8b', 'fcmle q0,q1,q2', 'facge s0,s1', 'fcmlt h0,h0,h1', 'facle h0,h0,h1']


def workload(w, f, kind):
    listing = fx['checked'](*fx['CLANG'], '-std=c99', '-O2', '-ffreestanding', '-S', '-x',
                            'c', '-', '-o', '-', data=FUNCTIONS).decode()
    for op in ('fcmlt', 'facge'):
        assert f'\t{op}\t' in listing
    probes, data = [], ['.section .rodata', '.p2align 4']
    sign, unit = 1 << (w-1), 1 << f
    inf = sign-unit
    one, snan, qnan = (inf-unit)//2, inf+1, inf+unit//2+13
    count = 128//w
    shape = str(count)+kind

    def case(op, a, b, mode=0):
        label = f'args{len(data)}'
        raw = b''.join(v.to_bytes(w//8, 'little') for v in a+b)
        data.append(label + ': .byte ' + ','.join(map(str, raw)))
        probes.extend([f'mov x3,#{mode}; msr fpcr,x3; msr fpsr,xzr; ldr q0,{label}; '
                       f'ldr q1,{label}+16; ' + op, 'mrs x4,fpsr; fmov d0,x4'])

    left = [0, sign, one, sign+one, inf, sign+inf, 1, sign+1]
    right = [sign, one, sign+one, sign+inf, inf, inf, 0, 1]
    for op in ('fcmeq', 'fcmlt', 'fcmle', 'fcmgt', 'fcmge', 'faclt', 'facle', 'facgt', 'facge'):
        for i in range(0, 8, count):
            case(f'{op} v0.{shape},v0.{shape},v1.{shape}', left[i:i+count], right[i:i+count])
        for x, y in [(qnan, one), (one, snan), (sign, 0)]:
            if w == 16 and op[3] == "l":
                continue
            case(f'{op} {kind}0,{kind}0,{kind}1', [x]*count, [y]*count)
        case(f'{op}.{shape} v0,v0,v1', [1]*count, [0]*count, 1 << (19 if w == 16 else 24))
        if op.startswith('fcm'):
            case(f'{op} v0.{shape},v0.{shape},#0.0', [sign+one, qnan]*(count//2), [0]*count)
            case(f'{op} {kind}0,{kind}0,#0', [snan]*count, [0]*count)
    if w == 32:
        case('bl negative', left[:4], right[:4])
        case('FCMLT.2S V0,V0,#0.00', [sign+one, 1, 0, 0], right[:4])
    if w == 64:
        case('bl magnitude', [sign+one, qnan], [one, sign+inf])
    source, probes = fx['observations'](probes, '\n'.join(data)+'\n', listing)
    return source.replace(b'.arch armv8-a\n', b'.arch armv8.2-a+fp16\n'), probes


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='arm64-masks-') as folder:
        tmp = Path(folder)
        lower = fx['lower_driver'](tmp)
        fx['reject_forms'](lower, BAD, '')
        for spec in [(16, 10, 'h'), (32, 23, 's'), (64, 52, 'd')]:
            fx['verify'](tmp, True, lower, *workload(*spec))
