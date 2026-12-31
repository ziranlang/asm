"""Compare complete SIMD results and sticky flags with Clang / QEMU."""
from pathlib import Path
import runpy
import tempfile

fx = runpy.run_path(str(Path(__file__).with_name('arm64-fp-extra.py')))
SOURCE = b'''
#include <arm_neon.h>
float32x4_t divide_step(float32x4_t a) {
    float32x4_t y = vrecpeq_f32(a);
    return vmulq_f32(y, vrecpsq_f32(a,y));
}
float64x2_t sqrt_step(float64x2_t a) {
    float64x2_t y = vrsqrteq_f64(a);
    return vmulq_f64(y, vrsqrtsq_f64(vmulq_f64(a,y),y));
}
float32x4_t reciprocal(float32x4_t a) { return vrecpeq_f32(a); }
float64x2_t inverse_root(float64x2_t a) { return vrsqrteq_f64(a); }
uint32x4_t fixed(uint32x4_t a) { return vrecpeq_u32(a); }
uint32x2_t fixed_root(uint32x2_t a) { return vrsqrte_u32(a); }
'''
BAD = ['frecpe v0.8b,v1.8b', 'frsqrte v0.4s,v1.2s', 'frecpe d0,s1',
       'frsqrte s0,v1.s[1]', 'frecpe.1d v0,v1', 'urecpe s0,s1',
       'ursqrte v0.2d,v1.2d', 'urecpe v0.4s,v1.4s,v2.4s', 'frsqrte q0,q1',
       'frecps v0.4s,v1.4s,v2.s[2]', 'frsqrts s0,s1,d2', 'frecps.2s v0,v1,v2.2s',
       'frsqrts v0.2d,v1.2d', 'frecps v0.16b,v1.16b,v2.16b']


def workload():
    listing = fx['checked'](*fx['CLANG'], '-std=c99', '-O2', '-ffreestanding', '-S', '-x',
                            'c', '-', '-o', '-', data=SOURCE).decode()
    for op in ('frecpe', 'frsqrte', 'urecpe', 'ursqrte', 'frecps', 'frsqrts'):
        assert f'\t{op}\t' in listing
    data = ['.section .rodata', '.p2align 4']
    probes = []

    def case(op, w, values, mode=0):
        label = f'args{len(data)}'
        raw = b''.join(v.to_bytes(w//8, 'little') for v in values)
        data.append(label + ': .byte ' + ','.join(map(str, raw)))
        code = f'mov x3,#{mode}; msr fpcr,x3; msr fpsr,xzr; ldr q0,{label}; '
        if len(raw) == 32:
            code += f'ldr q1,{label}+16; '
        probes.extend([code + op, 'mrs x4,fpsr; fmov d0,x4'])

    for w, f, kind in [(16, 10, 'h'), (32, 23, 's'), (64, 52, 'd')]:
        sign, unit = 1 << (w-1), 1 << f
        inf = sign-unit
        one = (inf-unit)//2
        count = 128//w
        shape = str(count)+kind
        values = [0, sign, inf, sign+inf, inf+1, sign+inf+unit//2+5, one, one+unit,
                  1, unit//4-1, unit//4, unit-1, unit, inf-1, inf-unit, sign+one,
                  one-1, one+1, one+unit//3, one+unit*3, sign+1, sign+inf-1, 2, 3]
        for op in ('frecpe', 'frsqrte'):
            for i in range(0, len(values), count):
                case(f'{op} v0.{shape},v0.{shape}', w, values[i:i+count])
            for mode in (0, 1 << 22, 2 << 22, 3 << 22):
                case(f'{op} {kind}0,{kind}0', w, [1 | (sign if mode & (1 << 22) else 0)]*count, mode)
            for value, mode in [(inf-1, 1 << 24), (1, 1 << 24), (sign+inf+1, 1 << 25)]:
                if w == 16 and mode == 1 << 24:
                    mode = 1 << 19
                case(f'{op}.{shape} v0,v0', w, [value]*count, mode)
        snan, qnan = inf+17, inf+unit//2+13
        pairs = [(0, inf), (sign+inf, sign), (one, inf), (inf, sign+one),
                 (qnan, snan), (snan, qnan), (qnan, sign+qnan), (one, sign+snan),
                 (one, one+unit), (one+unit, one+unit//2), (one+1, one-1), (1, 1),
                 (inf-1, one+unit), (inf-1, inf-1), (unit-1, inf-1), (sign+1, one)]
        for op in ('frecps', 'frsqrts'):
            for i in range(0, len(pairs), count):
                a, b = zip(*pairs[i:i+count])
                case(f'{op} v0.{shape},v0.{shape},v1.{shape}', w, a+b)
            for mode in (0, 1 << 22, 2 << 22, 3 << 22):
                for a, b in [(1, 1), (one+1, one-1), (one, one+unit+(unit//2 if op == 'frsqrts' else 0))]:
                    case(f'{op} {kind}0,{kind}0,{kind}1', w, [a]*count+[b]*count, mode)
            case(f'{op}.{shape} v0,v0,v1', w, [snan]*count+[qnan]*count, 1 << 25)
    case('bl divide_step', 32, [0x3f800000, 0x40400000, 0xbf000001, 0x7fc00002])
    case('bl sqrt_step', 64, [0x4000000000000000, 0x3ff123456789abcd])
    case('bl reciprocal', 32, [0x3f800000, 0x40400000, 0xbf000001, 0x7fc00002])
    case('bl inverse_root', 64, [0x4000000000000000, 0x3ff123456789abcd])
    case('bl fixed', 32, [0x7fffffff, 0x80000000, 0x80800000, 0xffffffff])
    case('bl fixed_root', 32, [0x3fffffff, 0x40000000, 0, 0])
    case('ursqrte.4s v0,v0', 32, [0x7fffffff, 0x80000000, 0x81000000, 0xffffffff])
    source, probes = fx['observations'](probes, '\n'.join(data)+'\n', listing)
    return source.replace(b'.arch armv8-a\n', b'.arch armv8.2-a+fp16\n'), probes


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='arm64-recip-') as folder:
        tmp = Path(folder)
        lower = fx['lower_driver'](tmp)
        fx['reject_forms'](lower, BAD, '')
        source, probes = workload()
        # The standalone driver used to truncate stdin before these literals.
        assert source.rindex(b': .byte ') >= 65536
        fx['verify'](tmp, True, lower, source, probes)
