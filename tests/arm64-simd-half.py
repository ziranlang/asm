"""Compare active half lanes, upper halves, aliases and sticky status with QEMU."""
from pathlib import Path
import runpy
import tempfile

fx = runpy.run_path(str(Path(__file__).with_name('arm64-fp-extra.py')))
DATA = '''
.section .rodata
.p2align 4
left: .hword 0x3c01,0xbc01,0x0001,0x8400,0x7bff,0x8000,0x7d23,0xfe34
right: .hword 0x3c01,0x4200,0x3800,0x3800,0x4000,0,0x7e35,0x3e00
single: .word 0x3f801000,0xbf801000,0x33800000,0x7f800123
other: .hword 0x8000,0,0x7e45,0x7d34,0xfc00,0x7c00,0x8001,0x3555
.text
'''


def workload():
    probes = []

    def case(code, mode=0):
        # Snapshot all 128 bits before placing the status in the next observation.
        probes.extend([f'mov x5,#{mode}; msr fpcr,x5; msr fpsr,xzr; ' +
                       'ldr q0,other; ldr q1,left; ldr q2,right; ' + code,
                       'mrs x5,fpsr; fmov d0,x5'])

    for lanes in ('4h', '8h'):
        d, a, b = [f'v{i}.{lanes}' for i in range(3)]
        case(f'fmov {d},#-1.5')
        for name in ('fabs fneg fsqrt frintn frinta frintx frinti frintp frintm frintz '
                     'scvtf ucvtf fcvtzs fcvtzu fcvtns fcvtnu fcvtas fcvtau fcvtms fcvtmu '
                     'fcvtps fcvtpu').split():
            case(f'{name} {d},{a}')
        for name in ('fadd fsub fmul fdiv fmla fmls fmin fmax fminnm fmaxnm '
                     'faddp fminp fmaxp fminnmp fmaxnmp fcmeq fcmgt fcmge').split():
            case(f'{name} {d},{a},{b}')
        for name in ('fminv', 'fmaxv', 'fminnmv', 'fmaxnmv'):
            case(f'{name} h0,{a}')
        for name in ('fmul', 'fmla', 'fmls'):
            case(f'{name} {d},{a},v0.h[7]')
            case(f'ldr q15,right; {name} {d},{d},v15.h[3]')
        for mode in (1 << 19, 1 << 25, 1 << 22, 2 << 22, 3 << 22):
            for op in ('fmul', 'fdiv', 'fmla', 'fminnm', 'faddp'):
                case(f'{op} {d},{a},{b}', mode)
            case(f'frintx {d},{b}', mode)
            case(f'scvtf {d},{a}', mode)
    for mode in (0, 1 << 19, 1 << 25, 1 << 22, 2 << 22, 3 << 22):
        case('fcvtl v0.4s,v1.4h', mode)
        case('fcvtl2 v0.4s,v0.8h', mode)
        case('ldr q0,single; fcvtn v0.4h,v0.4s', mode)
        case('ldr q1,single; fcvtn2 v0.8h,v1.4s', mode)
        case('ldr q0,single; fcvtn2 v0.8h,v0.4s', mode)
    for name in ('fminp', 'fmaxp', 'fminnmp', 'fmaxnmp', 'faddp'):
        case(f'{name} h0,v1.2h')
    for name in ('fmul', 'fmla', 'fmls'):
        case(f'{name} h0,h1,v2.h[7]')
    case('fdiv v0.4h,v1.4h,v2.4h; fmul v0.8h,v1.8h,v2.8h; fmov v0.4h,#1.0')
    source, probes = fx['observations'](probes, DATA, '')
    return source.replace(b'.arch armv8-a\n', b'.arch armv8.2-a+fp16\n', 1), probes


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='arm64-simd-half-') as folder:
        tmp = Path(folder)
        lower = fx['lower_driver'](tmp)
        fx['CLANG'].append('-march=armv8.2-a+fp16')
        fx['reject_forms'](lower, ['fadd v0.4h,v1.4h,v2.8h', 'fmla v0.8h,v1.8h,v16.h[0]',
                                   'fmul v0.4h,v1.4h,v2.h[8]', 'fmls v0.8h,v1.8h,v1.s[0]',
                                   'fcvtl2 v0.4s,v1.4h', 'fcvtn v0.8h,v1.4s',
                                   'fcvtl v0.4h,v1.4b', 'fcvtn2 v0.4h,v1.4s',
                                   'faddp h0,v1.4h', 'fminv h0,v1.2h', 'fmov v0.8h,#0.0',
                                   'fmov v0.4h,w1', 'fnmul v0.8h,v1.8h,v2.8h'], '')
        fx['verify'](tmp, True, lower, *workload())
