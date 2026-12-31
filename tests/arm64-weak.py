"""ELF unresolved weak addresses, guarded calls and repeated references."""
from pathlib import Path
import runpy
import tempfile

units = runpy.run_path(str(Path(__file__).with_name('arm64-units.py')))
compile_unit = units['compile_unit']
fx = units['fx']
SOURCE = b'''
extern long maybe(long) __attribute__((weak));
extern long optional __attribute__((weak));
long (*slot)(long) = maybe;
long *address = &optional;
long query(long x) {
    if (maybe) x = maybe(x);
    if (&optional) x += optional;
    if (slot) x += slot(3);
    if (address) x ^= *address;
    return x;
}
'''
BRANCH = b'''
.file "weak.s"
.text
.weak absent
.global check_link
check_link:
    mov x9,x30
    bl absent
1:  adr x10,1b
    sub x0,x30,x10
    b absent
    ret x9
'''


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='arm64-weak-') as folder:
        tmp = Path(folder)
        lower = fx['lower_driver'](tmp)
        probes = [f'mov x0,#{i}; bl {name}; fmov d0,x0' for i in (-1, 0, 7, 511)
                  for name in ('query', 'again', 'check_link')]
        main, _ = fx['observations'](probes, '\n.text\n', '')
        code = compile_unit(SOURCE)
        again = compile_unit(SOURCE.replace(b'query', b'again').replace(b'slot', b'slot2')
                                   .replace(b'address', b'address2'))
        if b':got:maybe' not in code or b'.weak\toptional' not in code:
            raise RuntimeError('missing Clang weak references')
        func = compile_unit(b'long maybe(long x) { return x*13; }')
        data = compile_unit(b'long optional = 37;')
        for definitions in ([], [func], [data], [func, data]):
            units['verify'](tmp, lower, [main, code, BRANCH, again, *definitions], probes)
        for body in ('.weak missing\n.file "other"\nbl missing',
                     '.weak missing\n.file "other"\n.data\n.quad missing',
                     '.weak missing\nadrp x0,:gottprel:missing', '.globl absent\nbl absent'):
            units['reloc']['reject'](lower, body)
