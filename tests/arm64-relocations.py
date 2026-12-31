"""Clang static pointers, function dispatch tables and GNU symbol aliases."""
from pathlib import Path
import runpy
import tempfile

from portable import run

fx = runpy.run_path(str(Path(__file__).with_name('arm64-fp-extra.py')))
SOURCE = b'''
long values[] = {9, -3, 77, 5};
long *ptr = values + 2;
long get(long i) { return values[i] + *ptr; }
long negate(long a) { return -a; }
long increment(long a) { return a+1; }
extern long alt(long) __attribute__((alias("negate")));
long (*ops[])(long) = {increment, alt};
long call(long x) { return ops[x&1](x); }
'''
DATA = '''
.set indirect, other
.set other, alt
.set numbers, values
.data
.p2align 3
links:
.xword indirect, numbers+8, last-8, later
later: .quad 12, -21
last: .quad 33
.text
'''


def workload(model):
    asm = fx['checked'](*fx['CLANG'], '-O2', '-ffreestanding', '-fno-pic', '-mcmodel=' + model,
                        '-S', '-x', 'c', '-', '-o', '-', data=SOURCE).decode()
    for token in ('.xword\tvalues+16', '.set alt, negate', 'br\t'):
        if token not in asm:
            raise RuntimeError(f'Clang did not emit {token}')
    probes = []
    for name in ('get', 'call', 'alt', 'indirect'):
        for i in range(4):
            probes.append(f'mov x0,#{i}; bl {name}; fmov d0,x0')
    for i in range(4):
        load = f'adrp x5,links; add x5,x5,:lo12:links; ldr x6,[x5,#{8*i}]; '
        action = 'ldr x0,[x6]' if i else 'mov x0,#37; blr x6'
        probes.append(load + action + '; fmov d0,x0')
    if model == 'large':
        for group in ('g0_nc', 'g1_nc', 'g2_nc', 'g3'):
            if f'#:abs_{group}:' not in asm:
                raise RuntimeError(f'missing Clang large-model group {group}')
        for reg in ('w', 'x'):
            for delta in ('+8', '+16', '+24'):
                # Start with ones so the checked high halfword must clear bits.
                parts = [f'mov {reg}5,#-1', f'movk {reg}5,:abs_g0_nc:values{delta}']
                if reg == 'x':
                    parts += [f'movk x5,:abs_g1_nc:values{delta}',
                              f'movk x5,:abs_g2_nc:values{delta}', f'movk x5,:abs_g3:values{delta}']
                else:
                    parts += [f'movk w5,:abs_g1:values{delta}']
                probes.append('; '.join(parts + ['ldr x0,[x5]', 'fmov d0,x0']))
        probes.append('movz x6,:abs_g0_nc:indirect; movk x6,:abs_g1:indirect; '
                      'mov x0,#42; blr x6; fmov d0,x0')
    return fx['observations'](probes, DATA, asm)


def reject(lower, body):
    src = '.text\nmain:\nret\n' + body + '\n'
    result = run(lower, input=src.encode())
    if result.returncode != 1 or result.stdout or b'AArch64 line' not in result.stderr:
        raise RuntimeError(f'accepted invalid relocation: {body}')


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='arm64-relocations-') as folder:
        tmp = Path(folder)
        lower = fx['lower_driver'](tmp)
        for body in ('.set alt,missing', '.set a,b\n.set b,a', '.set a,a',
                     '.data\n.quad unknown', '.data\n.word main+bad', '.data\n.xword main-65535'):
            reject(lower, body)
        fx['reject_forms'](lower, ['movk w0,:abs_g2_nc:main', 'movk x1,:abs_g3_nc:main',
                                   'movz x1,:abs_g1:main,lsl #16', 'movz sp,:abs_g0:main'], '')
        for model in ('small', 'large'):
            fx['verify'](tmp, True, lower, *workload(model))
