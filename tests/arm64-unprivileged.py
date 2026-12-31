"""EL0 LDTR/STTR transfers, unaligned offsets and reservation interference."""
from pathlib import Path
import runpy
import signal
import tempfile

atomic = runpy.run_path(str(Path(__file__).with_name('arm64-atomic.py')))
fx = atomic['fx']


def workload():
    probes = []

    def case(code, value=-1):
        probes.append(f'sub sp,sp,#544; add x6,sp,#256; mov x3,#-1; mov x4,#{value}; '
                      'mov x5,#0x8123; stp x4,x4,[x6]; cmp x5,x4; ' + code +
                      '; fmov d0,x3; ldr x7,[x6]; ins v0.d[1],x7; add sp,sp,#544')

    for suffix, reg in [('b', 'w'), ('h', 'w'), ('', 'w'), ('', 'x')]:
        for offset in (-256, -1, 0, 1, 255):
            addr = f'[x7,#{offset}]'
            case(f'add x7,sp,#{256-offset}; sttr{suffix} {reg}5,{addr}; ldtr{suffix} {reg}3,{addr}')
        case(f'sttr{suffix} {reg}5,[x6,#1]; ldtr{suffix} {reg}3,[x6,#1]')
        for offset in (7, 8):
            case(f'ldxr x8,[x6]; sttr{suffix} {reg}5,[x6,#{offset}]; stxr w3,xzr,[x6]')
    for suffix, reg in [('b', 'w'), ('b', 'x'), ('h', 'w'), ('h', 'x'), ('w', 'x')]:
        for value in (0, 127, 128, 32768, 0x80000000, -1):
            case(f'ldtrs{suffix} {reg}3,[x6]', value)
    case('sttr xzr,[sp,#3]; ldtr x3,[sp,#3]')
    case('mov x3,x6; ldtr x3,[x3]')
    case('ldtr xzr,[x6]; sttrb wzr,[x6]')
    return fx['observations'](probes, '\n.text\n', '')


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='arm64-unprivileged-') as folder:
        tmp = Path(folder)
        lower = fx['lower_driver'](tmp)
        fx['reject_forms'](lower, [
            'ldtr w1,[x2,#256]', 'sttrh w1,[sp,#-257]', 'ldtrb x0,[sp]', 'ldtrsw w1,[x2]',
            'ldtr x0,[x1,x2]', 'sttr x1,[sp,#8]!', 'ldtr x2,[sp],#8', 'sttrb w1,[w2]',
            'ldtrsh sp,[x0]', 'sttr x0,[xzr]', 'ldtr x1,=123'], '')
        fx['verify'](tmp, True, lower, *workload())
        for code in ('ldtr x1,[sp,#-7]', 'mov x2,#4096; sttrb w1,[x2,#-1]'):
            if atomic['saved'](tmp, code).returncode != -signal.SIGABRT:
                raise RuntimeError(f'out of bounds accepted for {code}')
        print('Unprivileged transfer bounds checks passed')
