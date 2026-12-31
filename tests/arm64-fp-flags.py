"""Check scalar results, NZCV and cumulative FPSR at default FPCR."""
from pathlib import Path
import runpy
import tempfile

fx = runpy.run_path(str(Path(__file__).with_name('arm64-fp-extra.py')))
IOC, DZC, OFC, UFC, IXC, QC = 1, 2, 4, 8, 16, 1 << 27


def workload():
    data = ['.section .rodata', '.p2align 4']
    probes, flags = [], []

    def case(code, status, clear=True):
        prefix = 'msr fpsr,xzr; ' if clear else ''
        probes.append(prefix + code + '; mrs x5,fpsr; ins v0.d[1],x5')
        flags.append(status)

    for reg, width, fraction in [('s', 32, 23), ('d', 64, 52)]:
        sign = 1 << (width-1)
        inf = sign - (1 << fraction)
        one = inf//2 - (1 << (fraction-1))
        two = one + (1 << fraction)
        three = two + (1 << (fraction-1))
        tiny, normal, large = 1, 1 << fraction, inf-1
        half = one - normal
        snan, qnan = inf+23, inf+(1 << (fraction-1))+42

        def load(*args):
            lines = []
            for i, value in enumerate(args, 1):
                label = f'fp{len(data)}'
                data.append(f'{label}: .xword {value:#x}')
                lines.append(f'ldr {reg}{i},{label}')
            return '; '.join(lines) + '; '

        def op(name, status, *args):
            registers = ','.join(f'{reg}{i}' for i in range(len(args)+1))
            case(load(*args) + f'{name} {registers}', status)

        op('fdiv', DZC, one, 0)
        op('fdiv', DZC, one, sign)
        op('fdiv', DZC, tiny, sign)
        op('fdiv', 0, sign | inf, sign)
        op('fdiv', 0, inf, 0)
        op('fdiv', IOC, 0, 0)
        op('fdiv', IOC, inf, inf)
        op('fdiv', IXC, one, three)
        op('fdiv', 0, three, two)
        op('fdiv', UFC | IXC, tiny, two)
        op('fdiv', 0, normal, two)
        op('fadd', 0, normal-1, tiny)
        op('fadd', IXC, one, tiny)
        op('fsub', IXC, sign | one, tiny)
        op('fsub', IOC, inf, inf)
        op('fadd', IOC, inf, inf | sign)
        op('fadd', OFC | IXC, large, large)
        op('fmul', OFC | IXC, large, two)
        op('fmul', 0, normal, half)
        op('fmul', UFC | IXC, normal, one-1)
        op('fmul', IOC, 0, inf)
        op('fnmul', IOC, inf, 0)
        op('fsqrt', IOC, sign | one)
        op('fsqrt', 0, sign)
        op('fsqrt', 0, two + normal)
        op('fsqrt', IXC, two)
        op('fmadd', IOC, 0, inf, one)
        op('fmadd', IOC, inf, one, sign | inf)
        op('fmadd', 0, large, two, sign | large)
        op('fmsub', 0, one, one, one)
        op('fnmsub', IXC, one, one, tiny)
        op('fnmadd', IXC, one, one, tiny)
        op('fadd', IOC, snan, one)
        op('fmul', 0, qnan, two)
        op('fsub', 0, two, qnan)
        op('fsub', IOC, two, snan)
        op('fmadd', IOC, 0, inf, qnan)
        op('fmadd', IOC, snan, qnan, sign | snan)
        op('fmadd', 0, qnan, one, sign | qnan)
        op('fmsub', 0, qnan, one, two)
        op('fdiv', IXC, three, sign | (two+1))
        op('fmul', IXC, one+1, one+1)
        op('fmadd', 0, one+1, one-2, sign | one)
        op('fmadd', UFC | IXC, tiny, half, tiny)
        op('fsqrt', IXC, normal+1)
        op('fminnm', 0, qnan, one)
        op('fmax', IOC, one, snan)
        op('fabs', 0, snan)
        op('fneg', 0, snan)
        op('frintx', IXC, half)
        op('frinti', 0, half)
        op('frintm', 0, half | sign)
        op('frintn', IOC, snan)
        for cmp, val, status in [('fcmp', qnan, 0), ('fcmp', snan, IOC), ('fcmpe', qnan, IOC)]:
            case(load(val) + f'{cmp} {reg}1,#0.0; fmov d0,xzr', status)
        for name, value, status in [('fcvtzs', qnan, IOC), ('fcvtzs', inf, IOC),
                                    ('fcvtzs', sign | half, IXC), ('fcvtzu', sign | half, IXC),
                                    ('fcvtmu', sign | half, IOC), ('fcvtpu', half, IXC),
                                    ('fcvtns', half, IXC), ('fcvtas', half, IXC),
                                    ('fcvtzs', one+31*normal, IOC),
                                    ('fcvtzs', sign | (one+31*normal), 0)]:
            case(load(value) + f'{name} w6,{reg}1; fmov s0,w6', status)
        for value, status in [(1 << (fraction+1), 0), ((1 << (fraction+1))+1, IXC),
                              (1 << 63, 0), ((1 << 64)-1, IXC)]:
            label = f'fp{len(data)}'
            data.append(f'{label}: .xword {value:#x}')
            case(f'ldr x6,{label}; ucvtf {reg}0,x6', status)
        case(f'mov x6,#-1; scvtf {reg}0,x6', 0)
        case(load(snan) + f'fcvt {"s" if reg == "d" else "d"}0,{reg}1', IOC)
    # FCVT must take the sign from S1 alone, even when D1 has other live lanes.
    case('mov x6,#-1; fmov d1,x6; mov w6,#0x7fc00000; ins v1.s[0],w6; fcvt d0,s1', 0)
    for val, status in [(large, OFC | IXC), (tiny, UFC | IXC), (one+1, IXC),
                        (one, 0), (inf, 0), (qnan, 0), (0x380fffffffffffff, UFC | IXC)]:
        case(load(val) + 'fcvt s0,d1', status)
    case('mov x6,#0x8000000; msr fpsr,x6; fmov d1,#1.0; fmov d2,xzr; fdiv d0,d1,d2', QC | DZC)
    case('fsqrt d0,d1', QC | DZC, False)
    case('fdiv d0,d2,d2', QC | DZC | IOC, False)
    case('fmov d3,#3.0; fdiv d0,d1,d3', QC | DZC | IOC | IXC, False)
    case('msr fpsr,xzr; fadd d0,d1,d1', 0, False)
    data.append('.text')
    return (*fx['observations'](probes, '\n'.join(data)+'\n', ''), flags)


def main(tmp):
    lower = fx['lower_driver'](tmp)
    source, probes, flags = workload()
    fx['verify'](tmp, True, lower, source, probes)
    native = fx['checked']('qemu-aarch64', tmp / 'native')
    for i, expected in enumerate(flags):
        actual = int.from_bytes(native[18*i+9:18*i+17], 'little')
        if actual != expected:
            raise RuntimeError(f'{probes[i]}: QEMU FPSR {actual:#x}, expected {expected:#x}')
    print(f'{len(flags)} independent FPSR expectations matched')


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='arm64-fp-flags-') as folder:
        main(Path(folder))
