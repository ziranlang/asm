"""Check both precisions and all FPCR rounding directions against QEMU."""
from pathlib import Path
import runpy
import tempfile

fx = runpy.run_path(str(Path(__file__).with_name('arm64-fp-extra.py')))


def workload():
    data = ['.section .rodata', '.p2align 4']
    probes = []

    def load(reg, *values):
        lines = []
        for index, value in enumerate(values, 1):
            label = f'bits{len(data)}'
            data.append(f'{label}: .xword {value:#x}')
            lines.append(f'ldr {reg}{index},{label}')
        return '; '.join(lines) + '; '

    for mode in range(4):
        def case(code):
            probes.append(f'mov x5,#{mode << 22}; msr fpcr,x5; msr fpsr,xzr; ' + code +
                          '; mrs x5,fpsr; ins v0.d[1],x5')

        for r, fraction in [('s', 23), ('d', 52)]:
            sign = 1 << (31 if r == 's' else 63)
            normal = 1 << fraction
            inf = sign - normal
            one = inf // 2 - normal // 2
            half, two = one-normal, one+normal
            three = two + normal//2

            def op(name, *values):
                regs = ','.join(f'{r}{i}' for i in range(len(values)+1))
                case(load(r, *values) + f'{name} {regs}')

            op('fadd', one, 1)
            op('fadd', sign | one, sign | 1)
            op('fsub', one, 1)
            op('fsub', one, one)
            op('fadd', sign, sign)
            op('fmul', one+1, one+1)
            op('fnmul', one+1, one+1)
            op('fdiv', one, three)
            op('fdiv', one, sign | three)
            op('fsqrt', two)
            op('fmadd', one+1, one+1, sign | one)
            op('fnmadd', one, one, sign | one)
            op('fmsub', one, 1, one)
            op('fmul', sign | 1, half)
            op('fdiv', 1, three)
            op('fmul', normal, one-1)
            op('fmul', inf-1, two)
            op('fadd', inf-1, 1)
            op('fadd', sign | (inf-1), sign | (inf-1))
            op('frintx', sign | half)
            op('frinti', one + normal//2)
            op('frintn', one + normal//2)
            case(load('x', 0xffffffffffffffff) + f'ucvtf {r}0,x1')
            case(load('x', (1 << 64) - (2*normal+1)) + f'scvtf {r}0,x1')
        for value in (0x3ff0000010000000, 0xbff0000010000000, 0x380fffffffffffff,
                      0x47effffff0000000, 0x47f0000000000000, 1, 0x8000000000000001):
            case(load('d', value) + 'fcvt s0,d1')
        case('mov w1,#-1; ucvtf s0,w1')
        case('fmov d1,#1.5; fcvtns x1,d1; fmov d0,x1')
        case('fmov d1,#1.5; fcvtzs x1,d1; fmov d0,x1')
        case('mov x5,#0x8000000; msr fpsr,x5; fmov d1,#2.0; fsqrt d0,d1; '
             'msr fpcr,xzr; fmov d1,xzr; fdiv d0,d0,d1')
    return fx['observations'](probes, '\n'.join(data) + '\n.text\n', '')


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='arm64-rounding-') as folder:
        tmp = Path(folder)
        fx['verify'](tmp, True, fx['lower_driver'](tmp), *workload())
