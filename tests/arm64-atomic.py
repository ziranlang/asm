"""AArch64 local exclusives, ordered loads/stores and barriers on private memory."""
from pathlib import Path
import runpy
import signal
import tempfile

from portable import COMPILER, READER, RUNNER, run

fx = runpy.run_path(str(Path(__file__).with_name('arm64-fp-extra.py')))
checked = fx['checked']
SOURCE = b'''
unsigned long bump(unsigned long *p, unsigned long n) {
    return __atomic_fetch_add(p, n, __ATOMIC_ACQ_REL);
}
unsigned swap(unsigned *p, unsigned expected, unsigned desired) {
    return __atomic_compare_exchange_n(p, &expected, desired, 0, __ATOMIC_SEQ_CST, __ATOMIC_ACQUIRE);
}
unsigned char flags(unsigned char *p) { return __atomic_fetch_xor(p, 128, __ATOMIC_RELAXED); }
unsigned short take(unsigned short *p) { return __atomic_exchange_n(p, 0, __ATOMIC_ACQUIRE); }
unsigned publish(unsigned *p, unsigned v) {
    __atomic_store_n(p,v,__ATOMIC_RELEASE);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    return __atomic_load_n(p,__ATOMIC_ACQUIRE);
}
'''


def workload():
    asm = checked(*fx['CLANG'], '-O2', '-mno-outline-atomics', '-ffreestanding',
                  '-S', '-x', 'c', '-', '-o', '-', data=SOURCE).decode()
    for token in ('ldaxr', 'stlxr', 'clrex', 'ldxrb', 'stxrb', 'ldaxrh', 'stxrh',
                  'ldar', 'stlr', 'dmb'):
        if f'\t{token}\t' not in asm and f'\t{token}\n' not in asm:
            raise RuntimeError(f'missing Clang instruction {token}')
    probes = []

    def case(code, result='x5'):
        # Report the result and every byte around narrow writes, plus NZCV.
        probes.append('sub sp,sp,#64; mov x10,sp; add x11,sp,#8; mov x3,#-1; '
                      'mov x4,#0x1234; stp x3,x3,[sp]; clrex; cmp x3,x4; ' + code +
                      f'; fmov d0,{result}; ldr x7,[sp]; ins v0.d[1],x7; add sp,sp,#64')

    for call in ('mov x1,#9; bl bump', 'mov w1,#-1; mov w2,#19; bl swap',
                 'mov w1,#0; mov w2,#19; bl swap', 'bl flags', 'bl take',
                 'mov w1,#47; bl publish'):
        case('mov x0,sp; ' + call, 'x0')
    for suffix, reg in [('b', 'w'), ('h', 'w'), ('', 'w'), ('', 'x')]:
        case(f'stlr{suffix} {reg}4,[sp]; ldar{suffix} {reg}5,[x10,#0]')
        for acquire in ('', 'a'):
            for release in ('', 'l'):
                ld = f'ld{acquire}xr{suffix} {reg}6,[sp,#0]'
                st = f'st{release}xr{suffix} w5,{reg}4,[x10]'
                case(f'{ld}; {st}; eor x5,x6,x5')
                case(f'{ld}; clrex #7; {st}')
    for mid in ('dmb ish; dsb sy; isb', 'dmb ISHLD; dsb oshst; isb sy',
                'dmb #11; dsb #15; isb #15', 'ldar x6,[sp]', 'str x4,[x11]',
                'strb w4,[sp,#7]', 'stur w4,[sp,#6]', 'stlrh w4,[x10]',
                'stp x4,x3,[sp]', 'movi v1.16b,#7; str q1,[sp]',
                'movi v1.16b,#7; st1 {v1.b}[7],[x10]', 'ldxr x6,[x11]',
                'stxr w6,x4,[x11]', 'stxr w6,x4,[sp]', 'clrex'):
        case(f'ldaxr x6,[x10]; {mid}; stlxr w5,x4,[sp]')
    case('stxr w5,x4,[sp]')
    case('ldxr x10,[x10]; stxr w5,xzr,[sp]')
    case('ldxr xzr,[sp]; stxr wzr,x4,[sp]; ldar x5,[sp]')
    case('ldxr x6,[sp]; stxr w5,x4,[x11]; stxr w6,x4,[sp]; orr w5,w5,w6,lsl #1')
    return fx['observations'](probes, '\n.text\n', asm)


def saved(tmp, body):
    src, image = tmp / 'monitor.aarch64.s', tmp / 'monitor.zx'
    src.write_text('.text\n.global main\nmain:\n' + body.replace('; ', '\n') + '\nret\n')
    checked(COMPILER, 'build', src, '--target', 'zx', '-o', image)
    src.unlink()
    checked(READER, image)
    return run(RUNNER, image)


def local_monitor(tmp):
    # QEMU user mode compares saved bytes and can miss same-value writes.
    # Our local reservation is invalidated by *any* overlapping store, even
    # when a second write restores the original bytes. Sizes must match.
    lines = ['sub sp,sp,#64', 'mov x0,#0', 'mov x1,#17', 'mov x2,#23',
             'add x7,sp,#8', 'movi v0.16b,#0', 'movi v1.16b,#0']
    for mid in ('str xzr,[x7]', 'str x2,[x7]; str xzr,[x7]', 'strb wzr,[sp,#15]',
                'sturh wzr,[sp,#7]', 'stp xzr,xzr,[sp]', 'stlr wzr,[x7]',
                'str q0,[sp]', 'stp d0,d1,[sp]', 'st1 {v0.16b},[sp]',
                'st2 {v0.8b,v1.8b},[sp]', 'st1 {v0.b}[2],[x7]'):
        lines.extend(['str xzr,[x7]', 'ldxr x3,[x7]', mid, 'stxr w4,x1,[x7]',
                      'eor w4,w4,#1', 'orr w0,w0,w4', 'ldr x3,[x7]', 'orr x0,x0,x3'])
    for load, store in [('x3', 'w1'), ('w3', 'x1')]:
        lines.extend([f'ldxr {load},[x7]', f'stxr w4,{store},[x7]', 'eor w4,w4,#1',
                      'orr w0,w0,w4', 'stxr w4,x1,[x7]', 'eor w4,w4,#1', 'orr w0,w0,w4'])
    lines.extend(['ldxr x3,[x7]', 'str xzr,[sp]', 'str xzr,[sp,#16]',
                  'stxr w4,x1,[x7]', 'orr w0,w0,w4', 'add sp,sp,#64'])
    result = saved(tmp, '; '.join(lines))
    if result.returncode or result.stderr:
        raise RuntimeError(f'local monitor failed {result.returncode}: {result.stderr!r}')
    for ins in ('ldxr x2,[x1]', 'ldarh w2,[x1]', 'stlr w2,[x1]', 'stlxr w3,x2,[x1]'):
        result = saved(tmp, 'sub x1,sp,#15; ' + ins)
        if result.returncode != -signal.SIGABRT:
            raise RuntimeError(f'unaligned {ins}: {result.returncode}')
    for body in ('ldarb w1,[sp]', 'mov x1,#4095; stlrb w2,[x1]'):
        if saved(tmp, body).returncode != -signal.SIGABRT:
            raise RuntimeError(f'out-of-range access accepted: {body}')
    print('Overlap, width, adjacent ranges, bounds and misalignment checks passed')


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='arm64-atomic-') as folder:
        tmp = Path(folder)
        lower = fx['lower_driver'](tmp)
        fx['reject_forms'](lower, ['ldxr x0,[x1,#8]', 'ldar x0,[w1]', 'ldar w0,[xzr]',
                                   'stlxr x0,x2,[x1]', 'stxr w0,x0,[x1]', 'stxr w1,x0,[x1]',
                                   'stlxrb w0,x2,[sp]', 'ldxrh x1,[sp]', 'stlr sp,[x1]',
                                   'ldaxr x0,[x1]!', 'stxr w0,w2,[x1],#4', 'ldaxr w1,[x0,x2]',
                                   'clrex #16', 'isb ish', 'dmb nonsense', 'dsb #16'], '')
        # Do not silently approximate pair exclusives, LSE or speculation barriers.
        for ins in ('ldxp x0,x1,[x2]', 'stlxp w3,x0,x1,[x2]', 'casal x0,x1,[x2]',
                    'ldadd w0,w1,[x2]', 'dsb #0', 'isb #3', 'ssbb'):
            src = f'.text\nmain:\n{ins}\nret\n'.encode()
            result = run(lower, input=src)
            if result.returncode != 1 or result.stdout or b'AArch64 line 3:' not in result.stderr:
                raise RuntimeError(f'unsupported instruction accepted: {ins}')
        fx['verify'](tmp, True, lower, *workload())
        local_monitor(tmp)
