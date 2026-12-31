"""Check FRINTTS and binary64 to binary32 round-to-odd, including FPSR."""
from pathlib import Path
import runpy
from struct import pack, unpack
import tempfile

fx = runpy.run_path(str(Path(__file__).with_name('arm64-fp-extra.py')))
fx['CLANG'].append('-march=armv8.5-a')
SOURCE = b'''
#include <arm_neon.h>
float32x2_t odd(float64x2_t x) { return vcvtx_f32_f64(x); }
float32x4_t append(float32x2_t a, float64x2_t x) { return vcvtx_high_f32_f64(a,x); }
float64x2_t bounded(float64x2_t x) { return vrnd32xq_f64(x); }
float32x4_t toward_zero(float32x4_t x) { return vrnd64zq_f32(x); }
'''
BAD = ['fcvtxn h0,s1', 'fcvtxn v0.4s,v1.2d', 'fcvtxn2 v0.2s,v1.2d',
       'fcvtxn2 s0,d1', 'fcvtxn v0.2s,v1.d[0]', 'fcvtxn.2s v0,v1',
       'frint32z v0.8h,v1.8h', 'frint32x s0,d1', 'frint64x v0.4s,v1.2s',
       'frint64z v0.2d,v1.d[1]', 'frint32x.1d v0,v1', 'frint64x d0,d1,d2']


def workload():
    listing = fx['checked'](*fx['CLANG'], '-std=c99', '-O2', '-ffreestanding', '-S', '-x',
                            'c', '-', '-o', '-', data=SOURCE).decode()
    for op in ('fcvtxn', 'fcvtxn2', 'frint32x', 'frint64z'):
        assert f'\t{op}\t' in listing
    data, probes = ['.section .rodata', '.p2align 4'], []

    def case(op, raw, mode=0):
        label = f'values{len(data)}'
        assert len(raw) == 16
        data.append(label + ': .byte ' + ','.join(map(str, raw)))
        probes.extend([f'mov x4,#{mode}; msr fpcr,x4; msr fpsr,xzr; ldr q0,{label}; '
                       f'ldr q1,{label}; {op}', 'mrs x4,fpsr; fmov d0,x4'])

    one, sign, inf = 0x3ff0000000000000, 1 << 63, 0x7ff0000000000000
    for x, y in [(0, sign), (one+1, one-1), (one+0x20000000, one+0x20000001),
                 (1, sign+1), (inf, inf+sign), (inf+17, sign+inf+(1 << 51)+7),
                 (874 << 52, (874 << 52)-1), (897 << 52, (897 << 52)-1),
                 (0x47efffffe0000000, 0x47efffffe0000001), (1151 << 52, sign+inf-1)]:
        raw = pack('<2Q', x, y)
        case('bl odd', raw)
        case('bl append', raw)
        case('fcvtxn2 v0.4s,v0.2d', raw, 1 << 22)
        case('fcvtxn s0,d0', raw, 2 << 22)
        case('fcvtxn v0.2s,v0.2d', raw, 3 << 24)
    case('bl bounded', pack('<2d', 2147483647.5, -2147483648.5))
    case('bl toward_zero', pack('<4f', -0.25, 0.25, 2**63, -2**63))
    for bits in (32, 64):
        top = 1 << (bits-1)
        for suffix in ('x', 'z'):
            op = f'frint{bits}{suffix}'
            for mode in range(4):
                for x, y in [(0.5, -0.5), (top-0.25, -top-0.75), (top, -top),
                             (float('inf'), float('-inf'))]:
                    case(f'{op} v0.2d,v0.2d', pack('<2d', x, y), mode << 22)
                case(f'{op}.2s v0,v0', pack('<4f', -1.5, 2.5, 3, 4), mode << 22)
            bound = unpack('<Q', pack('<d', top))[0]
            case(f'{op} v0.2d,v0.2d', pack('<2Q', bound-1, sign+bound+1))
            case(f'{op} d0,d0', pack('<2Q', inf+1, 0))
            case(f'{op} s0,s0', pack('<4I', 0xffc01234, 0, 0, 0), 1 << 25)
            case(f'{op} v0.4s,v0.4s', pack('<4I', 1, 0x80000001, 0, 0), 1 << 24)
    source, probes = fx['observations'](probes, '\n'.join(data)+'\n', listing)
    return source.replace(b'.arch armv8-a\n', b'.arch armv8.5-a\n'), probes


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='arm64-round-') as folder:
        tmp = Path(folder)
        lower = fx['lower_driver'](tmp)
        fx['reject_forms'](lower, BAD, '')
        fx['verify'](tmp, True, lower, *workload())
