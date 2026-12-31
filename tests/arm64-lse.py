"""Pair exclusives and Armv8.1 LSE against LLVM, QEMU, C99 and saved ZX."""
from pathlib import Path
import runpy
import signal
import tempfile

from portable import run

atomic = runpy.run_path(str(Path(__file__).with_name('arm64-atomic.py')))
fx = atomic['fx']
fx['CLANG'].append('-march=armv8.1-a+lse')
SOURCE = b'''
typedef unsigned __int128 wide;
wide bump128(wide *p, wide n) { return __atomic_fetch_add(p, n, 5); }
'''


def workload():
    asm = fx['checked'](*fx['CLANG'], '-O2', '-ffreestanding', '-S', '-x', 'c', '-',
                        '-o', '-', data=SOURCE).decode()
    if '\tcaspal\t' not in asm:
        raise RuntimeError('expected a Clang CASPAL loop')
    probes = []
    setup = ('sub sp,sp,#32; mov x2,#-5; mov x3,#17; mov x4,#9; mov x5,#33; '
             'mov x6,#-1; mov x10,sp; stp x2,x3,[sp]; cmp x2,x4; ')

    def scalar(code, result='x6'):
        probes.append(setup + code + f'; fmov d0,{result}; ldr x7,[sp]; '
                      'ins v0.d[1],x7; add sp,sp,#32')

    for i, (suffix, r) in enumerate([('b', 'w'), ('h', 'w'), ('', 'w'), ('', 'x')]):
        order = ('', 'a', 'l', 'al')[i]
        for name in ('add', 'clr', 'eor', 'set', 'smax', 'smin', 'umax', 'umin'):
            scalar(f'ld{name}{order}{suffix} {r}4,{r}6,[sp]')
            release = 'l' if i % 2 else ''
            scalar(f'st{name}{release}{suffix} {r}4,[x10]')
        scalar(f'swp{order}{suffix} {r}4,{r}4,[sp]', 'x4')
        scalar(f'cas{order}{suffix} {r}2,{r}4,[sp]', 'x2')
        scalar(f'cas{order}{suffix} {r}4,{r}2,[sp]', 'x4')
    scalar('ldaddal x4,x10,[x10]', 'x10')
    scalar('swpal xzr,xzr,[sp]')
    scalar('casal x2,x2,[sp]', 'x2')

    def pair(code, first=2, second=3):
        # Report both return registers and all 16 memory bytes separately.
        probes.append(setup + code + f'; fmov d0,x{first}; ins v0.d[1],x{second}')
        probes.append('ldr q0,[sp]; add sp,sp,#32')

    for r in ('w', 'x'):
        init = f'stp {r}2,{r}3,[sp]; '
        for order, change in [('', ''), ('a', 'mov x2,#0; '), ('l', 'mov x3,#0; '), ('al', '')]:
            pair(init + change + f'casp{order} {r}2,{r}3,{r}4,{r}5,[sp]')
        for ld, st in [('ldxp', 'stlxp'), ('ldaxp', 'stxp')]:
            load = init + f'{ld} {r}10,{r}7,[x10,#0]; '
            store = f'{st} w6,{r}4,{r}5,[sp,#0]'
            pair(load + store, 10, 7)
            for mid in ('', 'clrex; ', 'strb w4,[sp,#7]; '):
                pair(load + mid + store, 6, 7)
    pair('mov x0,sp; mov x2,#9; mov x3,#0; bl bump128', 0, 1)
    source, probes = fx['observations'](probes, '\n.text\n', asm)
    return source.replace(b'.arch armv8-a\n', b'.arch armv8.1-a+lse\n'), probes


def monitor(tmp):
    # QEMU can miss same-value stores. Test the local reservation directly.
    saved = atomic['saved']
    lines = ['sub sp,sp,#32', 'add x7,sp,#8', 'add x8,sp,#16', 'mov x0,#0', 'mov x1,#1']
    for load, mid, store, status in [
            ('ldxp w2,w3', '', 'stxr w4,x1', 1),
            ('ldxr x2', '', 'stxp w4,w1,w1', 1),
            ('ldxp x2,x3', 'stadd xzr,[x7]; ', 'stxp w4,x1,x1', 1),
            ('ldxp x2,x3', 'cas x2,xzr,[sp]; ', 'stxp w4,x1,x1', 1),
            ('ldxp x2,x3', 'swp xzr,xzr,[x8]; ', 'stxp w4,x1,x1', 0),
            ('ldxp x2,x3', 'stxp w5,x1,x1,[x8]; ', 'stxp w4,x1,x1', 1)]:
        lines.extend(['stp xzr,xzr,[sp]', 'stp xzr,xzr,[x8]', load + ',[sp]',
                      mid + store + ',[sp]', f'sub w4,w4,#{status}', 'orr w0,w0,w4'])
    result = saved(tmp, '; '.join(lines + ['add sp,sp,#32']))
    if result.returncode or result.stderr:
        raise RuntimeError(f'pair reservation failure: {result}')
    for ins in ('ldxp x2,x3,[x1]', 'stxp w0,x2,x3,[x1]', 'casp x2,x3,x4,x5,[x1]',
                'ldadd x2,x3,[x1]'):
        offset = 4 if ins.startswith('ldadd') else 8
        if saved(tmp, f'sub x1,sp,#{32-offset}; ' + ins).returncode != -signal.SIGABRT:
            raise RuntimeError(f'misaligned {ins} accepted')
    print('Pair shape, reservation invalidation and alignment checks passed')


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='arm64-lse-') as folder:
        tmp = Path(folder)
        lower = fx['lower_driver'](tmp)
        fx['reject_forms'](lower, [
            'ldxp x0,w1,[x2]', 'ldaxp x0,x1,[x2,#8]', 'stxp w1,x0,x1,[sp]',
            'stlxp w2,x0,x1,[x2]', 'casp w1,w2,w4,w5,[sp]', 'casp x0,x2,x4,x5,[sp]',
            'casp x0,x1,w4,w5,[sp]', 'cas x0,x1,[sp,#0]', 'ldadd x1,w2,[sp]',
            'staddalb w0,[sp]', 'swph x0,x1,[sp]', 'ldclra w1,w2,[w3]'], '')
        # LLVM accepts constrained unpredictable duplicate load destinations.
        result = run(lower, input=b'.text\nmain:\nldxp x0,x0,[sp]\nret\n')
        if result.returncode != 1 or result.stdout or b'AArch64 line 3:' not in result.stderr:
            raise RuntimeError('duplicate pair load destinations accepted')
        fx['verify'](tmp, True, lower, *workload())
        monitor(tmp)
