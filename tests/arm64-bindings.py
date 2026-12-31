"""AArch64 ELF local, global and weak references across Clang units."""
from pathlib import Path
import runpy
import tempfile

units = runpy.run_path(str(Path(__file__).with_name('arm64-units.py')))
compile_unit = units['compile_unit']
fx = units['fx']


def worker(name, seed):
    code = compile_unit(f'''
static long state = {seed};
__attribute__((noinline)) static long step(long x) {{ return state += x; }}
__attribute__((weak)) long hook(long x) {{ return x + {seed}; }}
__attribute__((weak)) long adjustment = {seed*3};
long (*{name}_step)(long) = step;
long *{name}_state = &state;
long {name}(long x) {{ return step(x) + hook(x) + adjustment; }}
'''.encode())
    for token in (b'\nstate:', b'\nstep:', b'.weak\thook', b'.weak\tadjustment'):
        if token not in code:
            raise RuntimeError(f'Clang did not emit {token}')
    return code


SHARED = b'''
long state = 500;
long step(long x) { return x - state; }
extern long hook(long), adjustment;
extern long (*left_step)(long), (*right_step)(long);
extern long *left_state, *right_state;
long (*callbacks[])(long) = {step, hook, hook};
long shared(long x) {
    return callbacks[x%3](x) + adjustment + *left_state - *right_state;
}
long indirect(long x) { return left_step(x) + right_step(x*2); }
'''
STRONG = b'long hook(long x) { return x*7; } long adjustment = -71;'


def workload():
    probes = [f'mov x0,#{i}; bl {name}; fmov d0,x0'
              for i in range(6) for name in ('left', 'shared', 'right', 'indirect', 'hook', 'step')]
    main, _ = fx['observations'](probes, '\n.text\n', '')
    left, right = worker('left', 17), worker('right', 83)
    shared, strong = compile_unit(SHARED), compile_unit(STRONG)
    for order in ([left, right, shared], [shared, right, left],
                  [left, shared, right, strong], [strong, right, shared, left]):
        yield [main, *order], probes


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='arm64-bindings-') as folder:
        tmp = Path(folder)
        lower = fx['lower_driver'](tmp)
        for body in ('.file "a"\nx: ret\n.file "b"\nbl x',
                     '.file "a"\n.local x\nx: ret\n.file "b"\n.data\n.quad x',
                     '.file "a"\n.equ K,7\n.file "b"\nmov w0,#K',
                     '.file "a"\n.local x\n.globl x\nx: ret',
                     '.file "a"\n.weak x\nx: ret\nx: ret',
                     '.file "a"\nx: ret\n.globl x\n.file "b"\n.globl x\nx: ret'):
            units['reloc']['reject'](lower, body)
        for objects, probes in workload():
            units['verify'](tmp, lower, objects, probes)
