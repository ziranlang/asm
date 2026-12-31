"""Link common objects once while keeping .local common storage private."""
from pathlib import Path
import runpy
import tempfile

units = runpy.run_path(str(Path(__file__).with_name('arm64-units.py')))
compile_unit = units['compile_unit']
fx = units['fx']


def worker(name, count, alignment, inc):
    code = compile_unit(f'''
long shared[{count}] __attribute__((aligned({alignment})));
static long local[4];
long {name}(long i) {{
    local[i] += shared[i];
    shared[i] += {inc};
    return local[i];
}}
'''.encode(), '-fcommon')
    if b'.local\tlocal' not in code or b'.comm\tshared' not in code:
        raise RuntimeError('Clang did not emit local and global common declarations')
    return code


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='arm64-common-') as folder:
        tmp = Path(folder)
        lower = fx['lower_driver'](tmp)
        left, right = worker('left', 4, 64, 3), worker('right', 2048, 8, 17)
        reader = compile_unit(b'''
extern long shared[];
long *ref = shared;
long inspect(long i) {
    ref[2047] += 9;
    return shared[i] + ref[2047] + ((unsigned long)ref & 63);
}''')
        strong = compile_unit(b'long shared[2048] __attribute__((aligned(64))) = {7,8,9,10};')
        probes = [f'mov x0,#{i}; bl {name}; fmov d0,x0' for i in (0, 1, 2, 3, 0, 3)
                  for name in ('inspect', 'left', 'right', 'inspect')]
        main, _ = fx['observations'](probes, '\n.text\n', '')
        for order in ([left, right], [right, left], [left, strong, right], [strong, right, left]):
            units['verify'](tmp, lower, [main, reader, *order], probes)
        for body in ('.comm a,16384,8\n.comm b,16384,8', '.comm a,8,3',
                     '.file "a"\n.local a\n.comm a,8,8\n.file "b"\n.data\n.quad a'):
            units['reloc']['reject'](lower, body)
