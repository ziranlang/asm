"""Static TLSDESC relaxation with GCC scratch registers and Clang local TLS."""
import os
from pathlib import Path
import re
import runpy
import shutil
import tempfile

from portable import run

tls = runpy.run_path(str(Path(__file__).with_name('arm64-tls.py')))
units = tls['units']
fx = units['fx']
SOURCE = b'''
static _Thread_local long slots[8] = {SEED, -7, 81, 33, -9, 17, 52, 64};
static _Thread_local long count;
long NAME(long x) {count+=x;return slots[x]+=count;}
'''
# Both static linkers turn the call into a NOP. Neither the scratch
# register nor LR should change, and X0 is the offset, not an address.
CHECK = b'''.file "scratch.s"
.section .tdata,"awT",@progbits
.p2align 3
object: .quad 89
.text
.global check
check:
    mov x9,x30
    mov x16,#37
    adrp x0,:tlsdesc:object
    ldr x16,[x0,#:tlsdesc_lo12:object]
    add x0,x0,:tlsdesc_lo12:object
    .tlsdesccall object
    blr x16
    mrs x10,tpidr_el0
    ldr x0,[x10,x0]
    add x0,x0,x16
    sub x11,x30,x9
    eor x0,x0,x11
    ret x9
'''


def gcc(source):
    cc = os.environ.get('AARCH64_GCC', 'aarch64-linux-gnu-gcc')
    args = ['-quiet'] if Path(cc).name == 'cc1' else ['-S', '-x', 'c']
    return fx['checked'](cc, *args, '-O2', '-ffreestanding', '-fPIC', '-mtls-dialect=desc',
                         '-ftls-model=global-dynamic', '-', '-o', '-', data=source)


def suite(tmp, lower):
    ld = shutil.which('aarch64-linux-gnu-ld')
    if not ld:
        raise RuntimeError('AArch64 GNU ld is required on PATH')
    left = gcc(SOURCE.replace(b'NAME', b'left').replace(b'SEED', b'17'))
    right = units['compile_unit'](SOURCE.replace(b'NAME', b'right').replace(b'SEED', b'43'),
                                  '-ftls-model=global-dynamic')
    if b'#:tlsdesc_lo12:.LANCHOR' not in left or not re.search(rb'blr\s+x(?!1\b)\d+', left):
        raise RuntimeError('missing GCC TLSDESC scratch register sequence')
    if b'.tlsdesccall slots' not in right or b'.tlsdesccall count' not in right:
        raise RuntimeError('missing Clang internal TLSDESC calls')
    probes = [f'mov x0,#{i}; bl {fn}; cmp x0,#0; fmov d0,x0'
              for i in (0, 2, 5, 7, 0, 5, 2) for fn in ('left', 'right')]
    probes.append('bl check; cmp x0,#0; fmov d0,x0')
    main, _ = fx['observations'](probes, '\n.text\n', '')
    for linker, objects in (('--ld-path='+ld, [left, right, CHECK]),
                            ('-fuse-ld=lld-19', [CHECK, right, left])):
        units['verify'](tmp, lower, [main, *objects], probes, startup=tls['STARTUP'], linker=linker)

    for reg in (b'x0', b'w16', b'sp', b'xzr'):
        bad = CHECK.replace(b'ldr x16', b'ldr '+reg).replace(b'blr x16', b'blr '+reg)
        units['reloc']['reject'](lower, bad.decode())
    for before, after in ((b'blr x16', b'blr x15'), (b'blr x16', b'blr w16'),
                          (b'[x0,#:', b'[x2,#:'), (b'object]', b'object]!'),
                          (b'call object', b'call missing')):
        units['reloc']['reject'](lower, CHECK.replace(before, after).decode())
    for decl, reason in ((b'', b'unresolved TLSDESC symbol object'),
                         (b'.weak object', b'unresolved TLSDESC symbol object'),
                         (b'.data\nobject: .quad 1', b'TLSDESC reference to non-TLS symbol object')):
        source = b'.text\nmain: ret\n' + decl + b'\n.text\n' + CHECK.split(b'.text\n')[1]
        result = run(lower, input=source)
        if result.returncode != 1 or result.stdout or reason not in result.stderr:
            raise RuntimeError(f'expected {reason!r}, got {result.stderr!r}')
    print('9 invalid TLSDESC sequences and 3 symbol diagnostics checked')


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='arm64-tlsdesc-') as folder:
        tmp = Path(folder)
        suite(tmp, fx['lower_driver'](tmp))
