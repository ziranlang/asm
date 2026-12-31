"""Scalar binary16 transfers, conversions and arithmetic vs Clang and QEMU."""
from pathlib import Path
import runpy
import tempfile

fx = runpy.run_path(str(Path(__file__).with_name('arm64-fp-extra.py')))
ARCH = '.arch armv8.2-a+fp16\n'


def workload():
    data = ['.section .rodata', '.p2align 4']
    probes = []

    def case(code, mode=0):
        probes.append(f'mov x5,#{mode}; msr fpcr,x5; msr fpsr,xzr; ' + code +
                      '; mrs x5,fpsr; ins v0.d[1],x5')

    def load(reg, value):
        label = f'bits{len(data)}'
        data.append(f'{label}: .xword {value:#x}')
        return f'ldr {reg},{label}; '

    def halves(*values):
        return ''.join(f'mov w6,#{value}; fmov h{i},w6; ' for i, value in enumerate(values, 1))

    for value in (0, 0x8000, 1, 0x83ff, 0x400, 0x3c00, 0x7bff, 0xfc00, 0xfe23, 0x7d23):
        case(halves(value) + 'fmov h0,h1')
        case(halves(value) + 'fmov x6,h1; fmov d0,x6')
        case(halves(value) + 'fmov w6,h1; fmov s0,w6')
        case(halves(value) + 'str h1,[sp,#-16]!; ldr h0,[sp],#16')
        for dest in ('s', 'd'):
            case(halves(value) + f'fcvt {dest}0,h1')
    case('mov x6,#-1; fmov h0,x6')
    case('fmov h0,#-1.5')
    case('fmov h0,#0.0')
    for mode in range(4):
        for value in (0x3ff0020000000000, 0x3ff0020000000001, 0xbff0020000000000,
                      0x3e60000000000000, 0x3f0fffffffffffff, 0x40effe0000000000,
                      0x40f0000000000000, 1, 0x8000000000000001):
            case(load('d1', value) + 'fcvt h0,d1', mode << 22)
        for value in (0x33800000, 0x387fc000, 0x38800000, 0x477fe000, 0x7f800000,
                      0xffc12345, 0x7f800001, 0x80000000):
            case(load('s1', value) + 'fcvt h0,s1', mode << 22)
        for name, args in [('fadd', (0x3c00, 1)), ('fsub', (0x3c00, 0x3c00)),
                           ('fmul', (0x7bff, 0x4000)), ('fnmul', (0x3c01, 0x3c01)),
                           ('fdiv', (0xbc00, 0x4200)), ('fdiv', (1, 0x4000)),
                           ('fsqrt', (0x4000,)), ('frintx', (0xb800,)), ('frinti', (0x3e00,)),
                           ('fmadd', (0x3c01, 0x3c01, 0xbc00)), ('fmsub', (1, 0x3c00, 0x3c00)),
                           ('fnmadd', (0x3c00, 0x3c00, 0xbc00)), ('fnmsub', (1, 1, 0x8000))]:
            regs = ','.join(f'h{i}' for i in range(len(args)+1))
            case(halves(*args) + f'{name} {regs}', mode << 22)
        case('mov x1,#-1; ucvtf h0,x1', mode << 22)
        case('mov w1,#-65520; scvtf h0,w1', mode << 22)
        case('mov w1,#2049; scvtf h0,w1', mode << 22)
    for mode in (0, 1 << 19, 1 << 24, 1 << 25):
        case(load('s1', 1) + 'fcvt h0,s1', mode)
        case(load('s1', 0x33800000) + 'fcvt h0,s1', mode)
        case(load('d1', 0xfff0000000004321) + 'fcvt h0,d1', mode)
        case(halves(1) + 'fcvt d0,h1', mode)
        case(halves(0xfd11) + 'fcvt s0,h1', mode)
        case(halves(1, 1) + 'fadd h0,h1,h2', mode)
        case(halves(0x8400, 0x3800) + 'fmul h0,h1,h2', mode)
        case(halves(0xfe23, 0x7d45) + 'fmin h0,h1,h2', mode)
        case(halves(0xfe23, 1) + 'fmaxnm h0,h1,h2', mode)
        case(halves(1) + 'fcvtzs x1,h1; fmov d0,x1', mode)
        case(halves(1, 0x8000) + 'fcmp h1,#0.0; fcsel h0,h1,h2,eq', mode)
        case(halves(0xfe23) + 'fcmpe h1,h1; fabs h0,h1', mode)
        case(halves(0x7c00, 0) + 'fmul h0,h1,h2', mode)
        case(halves(0x3c00, 0) + 'fdiv h0,h1,h2', mode)
    case(halves(0xffff) + 'scvtf h0,h1')
    case(halves(0x7bff) + 'fcvtzs h0,h1')
    case(halves(0x7c00) + 'fcvtzu h0,h1')
    # Accumulate round-trip mismatches over all encodings. Only signalling NaNs
    # change, setting IOC and the quiet bit. Check both widening paths.
    for dest in ('s', 'd'):
        case(f'mov w8,#0; mov w9,#0; sweep{dest}:; msr fpsr,xzr; fmov h1,w8; '
             f'fcvt {dest}2,h1; fcvt h0,{dest}2; fmov w10,h0; mrs x11,fpsr; '
             'and w12,w8,#0x7fff; mov w13,#0x7c01; sub w12,w12,w13; '
             'cmp w12,#511; cset w12,lo; eor w11,w11,w12; orr w9,w9,w11; '
             'orr w12,w8,w12,lsl #9; eor w10,w10,w12; orr w9,w9,w10; '
             f'add w8,w8,#1; tbnz w8,#16,end{dest}; b sweep{dest}; end{dest}:; fmov s0,w9')
    source, probes = fx['observations'](probes, '\n'.join(data) + '\n.text\n', '')
    return source.replace(b'.arch armv8-a\n', ARCH.encode(), 1), probes


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='arm64-half-') as folder:
        tmp = Path(folder)
        lower = fx['lower_driver'](tmp)
        fx['CLANG'].append('-march=armv8.2-a+fp16')
        fx['reject_forms'](lower, ['fcvt h0,h1', 'fcvt h0,b1', 'fadd h0,s1,h2',
                                   'fmov h0,sp', 'fmov h0,s1', 'fmov h0,#1.1'], '')
        fx['verify'](tmp, True, lower, *workload())
        raw = fx['checked']('qemu-aarch64', tmp / 'native')
        if any(raw[-36:-28] + raw[-18:-10]):
            raise RuntimeError('binary16 round-trip or signalling NaN mismatch')
        print('All 65536 half encodings round-tripped via both single and double')
