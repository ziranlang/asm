"""Compare separately linked AArch64 objects to one stream of Clang units."""
from pathlib import Path
import runpy
import tempfile

from portable import COMPILER, READER, RUNNER

reloc = runpy.run_path(str(Path(__file__).with_name('arm64-relocations.py')))
fx = reloc['fx']
checked = fx['checked']
CLANG = fx['CLANG']
DISPATCH = b'''
extern long first(long), second(long), bias;
long (*table[])(long) = {first, second};
long dispatch(long x) { return table[x&1](x) + bias; }
'''


def compile_unit(source, *flags):
    return checked(*CLANG, '-O2', '-ffreestanding', '-fPIC', *flags, '-S', '-x', 'c', '-',
                   '-o', '-', data=source)


def verify(tmp, lower, units, probes, startup=b'', linker='-fuse-ld=lld-19', reference=(),
           stdin=b'', archives=()):
    objects = []
    for i, unit in enumerate([*units, *reference]):
        obj = tmp / f'unit{i}.o'
        checked(*CLANG, '-c', '-x', 'assembler', '-', '-o', obj, data=unit)
        objects.append(obj)
    native = tmp / 'native'
    linux = '.global putchar\n' + fx['fixture']['LINUX'].replace('_start:\n', '_start:\n' + startup.decode())
    checked(*CLANG, '-nostdlib', '-static', linker, *objects, *archives, '-x', 'assembler', '-',
            '-o', native, data=linux.encode())
    expected = checked('qemu-aarch64', native, data=stdin)
    if len(expected) != 18 * len(probes):
        raise RuntimeError(f'bad QEMU output length {len(expected)}')
    source = b'\n'.join(units)
    c = checked(lower, data=source)
    host = tmp / 'host'
    checked('cc', '-std=c99', '-O2', '-x', 'c', '-', '-lm', '-o', host, data=c)
    outputs = [('C99', checked(host, data=stdin))]
    for suffix, data in [('c', c), ('aarch64.s', source)]:
        src, image = tmp / ('units.' + suffix), tmp / (suffix + '.zx')
        src.write_bytes(data)
        checked(COMPILER, 'build', src, '--target', 'zx', '-o', image)
        src.unlink()
        checked(READER, image)
        outputs.append((suffix + '/saved ZX', checked(RUNNER, image, data=stdin)))
    for name, output in outputs:
        if len(output) != len(expected):
            raise RuntimeError(f'{name}: {len(output)} bytes, expected {len(expected)}')
        for i, probe in enumerate(probes):
            span = slice(i*18, (i+1)*18)
            if output[span] != expected[span]:
                raise RuntimeError(f'{name}: {probe}: {output[span].hex()} != {expected[span].hex()}')
    print(f'{len(units)} objects, {len(probes)} linked QEMU observations matched C99 and both saved ZX paths')


def workload():
    probes = [f'mov x0,#{i}; bl dispatch; fmov d0,x0' for i in range(-4, 36)]
    main, _ = fx['observations'](probes, '\n.text\n', '')
    units = [main, compile_unit(DISPATCH)]
    for name, factor in [('first', 3), ('second', 7)]:
        source = 'long ' + name + '(long x) { switch (x>>1) {\n' + ''.join(
            f'case {i}: return (x*{factor+6*i}) ^ {17*i};\n' for i in range(16)) + (
            f'default: return -{factor}; }} }}')
        unit = compile_unit(source.encode())
        if b'.LJTI0_0:' not in unit or b'.Lfunc_end0:' not in unit:
            raise RuntimeError('missing repeated Clang jump table labels')
        units.append(unit)
    units.append(b'.file "bias.s"\n.data\n.globl bias\n.set bias,.Lvalue\n.file 1 "bias.s"\n.Lvalue: .quad 93\n')
    return units, probes


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='arm64-units-') as folder:
        tmp = Path(folder)
        lower = fx['lower_driver'](tmp)
        for body in ('.file "a"\n.Lx: ret\n.file "b"\nb .Lx', '.file "a"\n.Lx: ret\n.Lx: ret',
                     '.file "a"\n.globl f\nf: ret\n.file "b"\nf: ret\n.global f', '.file "a"\nb 1f\n.file "b"\n1: ret',
                     '.extern missing\nbl missing', '.data\n.quad missing'):
            reloc['reject'](lower, body)
        units, probes = workload()
        verify(tmp, lower, units, probes)
        verify(tmp, lower, [units[0], *reversed(units[1:])], probes)
