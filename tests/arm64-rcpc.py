"""RCpc acquire loads and unscaled release stores on private memory."""
from pathlib import Path
import runpy
import signal
import tempfile

atomic = runpy.run_path(str(Path(__file__).with_name('arm64-atomic.py')))
fx = atomic['fx']
fx['CLANG'].append('-march=armv8.5-a')
SOURCE = b'''
unsigned long read64(unsigned long *p) { return __atomic_load_n(p, 2); }
unsigned short read16(unsigned short *p) { return __atomic_load_n(p+2, 2); }
void write32(unsigned *p, unsigned v) { __atomic_store_n(p-2, v, 3); }
'''


def workload():
    asm = fx['checked'](*fx['CLANG'], '-O2', '-ffreestanding', '-S', '-x', 'c', '-',
                        '-o', '-', data=SOURCE).decode()
    for op in ('ldapr', 'ldapurh', 'stlur'):
        if f'\t{op}\t' not in asm:
            raise RuntimeError(f'expected Clang to emit {op}')
    probes = []

    def case(code, result='x3', value=-5):
        probes.append(f'sub sp,sp,#544; add x6,sp,#256; mov x3,#-1; mov x4,#{value}; '
                      'mov x5,#0x1234; stp x4,x4,[x6]; cmp x5,x4; ' + code +
                      f'; fmov d0,{result}; ldr x7,[x6]; ins v0.d[1],x7; add sp,sp,#544')

    case('mov x0,x6; bl read64', 'x0')
    case('mov x0,x6; bl read16', 'x0')
    case('add x0,x6,#8; mov w1,w5; bl write32; ldapr w3,[x6]')
    for suffix, reg in [('b', 'w'), ('h', 'w'), ('', 'w'), ('', 'x')]:
        case(f'ldapr{suffix} {reg}3,[x6,#0]')
        case(f'ldapur{suffix} {reg}3,[x6]')
        case(f'add x7,x6,#256; stlur{suffix} {reg}5,[x7,#-256]; ldapur{suffix} {reg}3,[x7,#-256]')
        case(f'ldxr x8,[x6]; stlur{suffix} {reg}5,[x6]; stxr w3,xzr,[x6]')
        case(f'ldxr x8,[x6]; stlur{suffix} {reg}5,[x6,#8]; stxr w3,xzr,[x6]')
    for suffix, reg in [('b', 'w'), ('b', 'x'), ('h', 'w'), ('h', 'x'), ('w', 'x')]:
        for value in (-1, 0x7f, 0x80, 0x8000, 0x80000000):
            case(f'sub x7,x6,#8; ldapurs{suffix} {reg}3,[x7,#8]', value=value)
    case('add x7,sp,#1; stlurb w5,[x7,#255]; ldapursb x3,[x7,#255]')
    case('stlur xzr,[sp,#16]; ldapur x3,[sp,#16]')
    case('ldapur x6,[x6]; add x9,sp,#256; mov x3,x6; mov x6,x9')
    source, probes = fx['observations'](probes, '\n.text\n', asm)
    return source.replace(b'.arch armv8-a\n', b'.arch armv8.5-a\n'), probes


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='arm64-rcpc-') as folder:
        tmp = Path(folder)
        lower = fx['lower_driver'](tmp)
        fx['reject_forms'](lower, [
            'ldapr x1,[sp,#8]', 'ldaprb x2,[x0]', 'ldaprh w3,[xzr]', 'ldapur x0,[w1]',
            'ldapur w0,[x1,#256]', 'stlurb w0,[x2,#-257]', 'ldapursh x1,[x0,x2]',
            'ldapursw w0,[x1]', 'stlurh x0,[sp]', 'stlur sp,[x1]', 'stlur x0,[sp,#8]!',
            'ldapursb x1,[x0],#1'], '')
        fx['verify'](tmp, True, lower, *workload())
        for ins in ('ldaprh w1,[x2]', 'ldapur x1,[sp,#-15]', 'stlur w1,[sp,#-7]',
                    'ldapurb w1,[sp,#0]'):
            if atomic['saved'](tmp, 'sub x2,sp,#15; ' + ins).returncode != -signal.SIGABRT:
                raise RuntimeError(f'bad address accepted for {ins}')
        print('RCpc bounds and alignment checks passed')
