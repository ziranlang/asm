"""Initial-exec TLS in named ELF sections with unit-local symbols and anchors."""
import os
from pathlib import Path
import runpy
import shutil
import tempfile

from portable import run

tls = runpy.run_path(str(Path(__file__).with_name('arm64-tls.py')))
units = tls['units']
fx = units['fx']
SOURCE = b'''
static _Thread_local long slots[8] __attribute__((section("local_state"), aligned(32)))
    = {SEED, -7, 81, 33, -9, 17, 52, 64};
static _Thread_local long counter;
extern _Thread_local long shared;
long NAME(long i) {
    counter += i+SEED;
    shared += slots[i];
    slots[i] ^= counter;
    return slots[i] + shared*3 + counter;
}
'''
DATA = b'''
_Thread_local long shared __attribute__((section("shared_state"))) = -17;
long read_shared(void) { return shared; }
'''


ZERO = b'''.file "zero.s"
.text
.global bump
bump:
    .pushsection zero_state,"awT",%nobits
    .balign 16
counter: .zero 16
    .popsection
    mrs x1,tpidr_el0
    adrp x2,:gottprel:counter
    ldr x2,[x2,#:gottprel_lo12:counter]
    add x2,x1,x2
    ldr x3,[x2,#8]
    add x0,x0,x3
    str x0,[x2,#8]
    ret
'''


def compile_ie(source, model, gcc):
    flags = ['-ftls-model=initial-exec', '-mcmodel='+model]
    if not gcc:
        return units['compile_unit'](source, *flags)
    cc = os.environ.get('AARCH64_GCC', 'aarch64-linux-gnu-gcc')
    args = ['-quiet'] if Path(cc).name == 'cc1' else ['-S', '-x', 'c']
    return fx['checked'](cc, *args, '-O2', '-ffreestanding', '-fPIC', *flags,
                         '-', '-o', '-', data=source)


def suite(tmp, lower):
    linker = shutil.which('aarch64-linux-gnu-ld')
    if not linker:
        raise RuntimeError('AArch64 GNU ld is required on PATH for tiny TLS')
    probes = [f'mov x0,#{i}; bl {fn}; cmp x0,#0; fmov d0,x0'
              for i in (0, 7, 2, 4, 0, 3, 7, 1) for fn in ('left', 'right', 'read_shared')]
    main, _ = fx['observations'](probes, '\n.text\n', '')
    for model in ('small', 'tiny'):
        left = compile_ie(SOURCE.replace(b'NAME', b'left').replace(b'SEED', b'11'), model, True)
        right = compile_ie(SOURCE.replace(b'NAME', b'right').replace(b'SEED', b'29'), model, False)
        data = compile_ie(DATA, model, False)
        for obj, name in ((left, b'.LANCHOR'), (right, b'slots')):
            if b'local_state,"awT"' not in obj or b':gottprel:'+name not in obj:
                raise RuntimeError('missing named local TLS or initial-exec relocation')
            if (b':gottprel_lo12:' in obj) != (model == 'small'):
                raise RuntimeError('wrong initial-exec address sequence')
        for order in ([left, right, data], [data, right, left]):
            units['verify'](tmp, lower, [main, *order], probes, startup=tls['STARTUP'],
                            linker='--ld-path='+linker)

        # Neither an ordinary external nor a weak declaration can supply a
        # TP offset without a definition in this static image.
        for obj in (left, right):
            reject(lower, obj, b'unresolved initial-exec TLS symbol shared')
    probes = [f'mov x0,#{i}; bl bump; cmp x0,#0; fmov d0,x0' for i in (9, 5, -17, 1)]
    main, _ = fx['observations'](probes, '\n.text\n', '')
    units['verify'](tmp, lower, [main, data, ZERO], probes, startup=tls['STARTUP'],
                    linker='--ld-path='+linker)
    reject(lower, b'.text\n.weak opt\nldr x1,:gottprel:opt\n',
           b'unresolved initial-exec TLS symbol opt')
    reject(lower, b'.text\nldr x2,[x1,:gottprel_lo12:main]\n',
           b'initial-exec reference to non-TLS symbol main')
    # A private definition in a different file cannot satisfy the import.
    reject(lower, ZERO + b'.file "other"\n.text\nadrp x0,:gottprel:counter\n',
           b'unresolved initial-exec TLS symbol counter')
    decl = '.section local_state,"awT",@progbits\nslot: .quad 11\n.text\n'
    for op in ('ldr w1,:gottprel:slot', 'adrp w2,:gottprel:slot',
               'ldr x4,[x3,:gottprel_lo12:slot]!', 'ldr x1,:gottprel:slot+8',
               'ldr x1,:got:slot', 'str x1,[x3,:gottprel_lo12:slot]'):
        units['reloc']['reject'](lower, decl + op)
    for directive in ('.section state,"awT",@nobits\n.byte 3',
                      '.section state,"axT",@progbits', '.section state,"awT",@note',
                      '.section state,"awT",@progbits\n.section state,"awT",@nobits'):
        units['reloc']['reject'](lower, directive)
    print('7 initial-exec symbol diagnostics and 10 invalid forms checked')


def reject(lower, source, reason):
    result = run(lower, input=b'.text\nmain: ret\n' + source)
    if result.returncode != 1 or result.stdout or reason not in result.stderr:
        raise RuntimeError(f'expected {reason!r}, got {result.stderr!r}')


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='arm64-tls-ie-') as folder:
        tmp = Path(folder)
        suite(tmp, fx['lower_driver'](tmp))
