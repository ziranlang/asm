"""All incoming NZCV states, FlagM partial writes and FlagM2 conversions."""
from pathlib import Path
import runpy
import tempfile

fx = runpy.run_path(str(Path(__file__).with_name('arm64-fp-extra.py')))
fx['CLANG'].append('-march=armv8.5-a')


def workload():
    probes = []

    def case(flags, op, value=0):
        # Read NZCV both via MRS and through consumers of carry and overflow.
        probes.append(f'mov x3,#{flags << 28}; msr nzcv,x3; mov x4,#{value}; {op}; '
                      'mrs x5,nzcv; adc x6,xzr,xzr; cinc x6,x6,vs; '
                      'fmov d0,x5; ins v0.d[1],x6')

    for flags in range(16):
        for op in ('cfinv', 'axflag', 'xaflag'):
            case(flags, op)
        case(flags, f'rmif x4,#0,#{flags}', 0xa)
        case(flags, f'rmif x4,#63,#{15-flags}', -6)
    for shift in (1, 31, 32, 60, 61, 62, 63):
        case(0, f'rmif x4,#{shift},#15', 0xaaaaaaaaaaaaaaaa)
    for bits in (8, 16):
        for flags in (0, 15):
            for value in (0, 1, (1 << (bits-1))-1, 1 << (bits-1), (1 << bits)-1,
                          1 << bits, 3 << (bits-1), -1):
                case(flags, f'setf{bits} w4', value)
    case(15, 'rmif xzr,#0,#15')
    case(15, 'setf8 wzr')
    source, probes = fx['observations'](probes, '\n.text\n', '')
    return source.replace(b'.arch armv8-a\n', b'.arch armv8.5-a\n'), probes


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='arm64-flagm-') as folder:
        tmp = Path(folder)
        lower = fx['lower_driver'](tmp)
        fx['reject_forms'](lower, [
            'cfinv x0', 'axflag #1', 'xaflag w1', 'rmif w1,#0,#0', 'rmif sp,#1,#15',
            'rmif x1,#64,#0', 'rmif x0,#0,#16', 'rmif x1,#-1,#1', 'rmif x2,#3',
            'setf8 x0', 'setf16 wsp', 'setf16 w0,w1'], '')
        fx['verify'](tmp, True, lower, *workload())
