"""Compare Clang soft-float casts with the armel libgcc EABI helpers."""
from pathlib import Path
from random import Random
from struct import pack
from subprocess import run
from tempfile import TemporaryDirectory

from arm32_abi import setup
from arm32_units import BUILD, CLANG, compile_unit

LIBGCC = (Path.home() / '.local/opt/ziran-linux-cross/usr/lib/gcc-cross/'
          'arm-linux-gnueabi/14/libgcc.a')
TYPES = {'i': 'int', 'ui': 'unsigned', 'l': 'long long', 'ul': 'unsigned long long',
         'f': 'float', 'd': 'double'}
NAMES = ('i2f', 'ui2f', 'i2d', 'ui2d', 'l2f', 'ul2f', 'l2d', 'ul2d',
         'f2iz', 'f2uiz', 'd2iz', 'd2uiz', 'f2lz', 'f2ulz', 'd2lz', 'd2ulz', 'f2d', 'd2f')


def casts(mode):
    bodies = []
    for name in NAMES:
        src, dst = name.rstrip('z').split('2')
        bodies.append(f'{TYPES[dst]} cast_{name}({TYPES[src]} x){{return ({TYPES[dst]})x;}}')
    unit = compile_unit(mode, '\n'.join(bodies), '-mfloat-abi=soft')
    for name in NAMES:
        assert b'__aeabi_'+name.encode() in unit, (mode, name)
    return unit


def inputs(name):
    src = name.split('2')[0]
    width = 32 if src in ('i', 'ui', 'f') else 64
    sign = 1 << (width-1)
    values = [0, 1, sign, sign+1, sign-1, 2*sign-1]
    if src in ('f', 'd'):
        frac = 23 if width == 32 else 52
        inf = sign - (1 << frac)
        for a in (inf, inf+1, inf+(1 << (frac-1))+123, inf-1, 1 << frac, (1 << frac)-1):
            values.extend((a, a | sign))
        for v in (0.5, 1.5, 7.875, 2**31, 2**32, 2**63, 2**64):
            a = int.from_bytes(pack('<f' if width == 32 else '<d', v), 'little')
            for delta in (-1, 0, 1):
                values.extend((a+delta, (a+delta) | sign))
        if width == 64:
            for a in (0x3690000000000000, 0x380fffffe0000000, 0x3ff0000010000000,
                      0x3ff0000030000000, 0x47effffff0000000):
                for delta in (-1, 0, 1):
                    values.extend((a+delta, (a+delta) | sign))
    else:
        for bit in (24, 25, 30, 31, 53, 54, 62, 63):
            if bit >= width:
                continue
            for precision in (24, 53):
                if bit >= precision:
                    for delta in (-1, 0, 1):
                        a = (1 << bit) + (1 << (bit-precision)) + delta
                        values.extend((a, 2*sign-a))
    rng = Random(1901)
    values.extend(rng.getrandbits(width) for _ in range(48))
    return list(dict.fromkeys(values))


def driver(mode):
    lines = ['.syntax unified', '.text', '.'+mode, '.global main', '.type main,%function',
             'main:', 'push {r4-r8,lr}']
    # Keep ARM entirely soft-float. In Thumb verify conversions also ignore
    # directed rounding, FZ and DN, and preserve existing sticky flags.
    if mode == 'thumb':
        lines += ['.fpu neon', 'movw r0,#2', 'movt r0,#0x0340', 'vmsr fpscr,r0']
    data = ['.data', '.balign 8']
    seen = set()
    rows = []
    for name in NAMES:
        size = 8 if name.rstrip('z').endswith(('d', 'l')) else 4
        values = inputs(name)
        src = name.split('2')[0]
        lines += [f'ldr r4,=values_{src}', f'mov r5,#{len(values)}', f'.Lnext_{name}:', 'ldmia r4!,{r0,r1}',
                  f'bl cast_{name}', 'mov r6,r0', 'mov r7,r1']
        for reg in ('r6', 'r7')[:size//4]:
            lines += ['mov r8,#4', f'.Lbyte_{name}_{reg}:', f'and r0,{reg},#255',
                      'bl putchar', f'lsr {reg},{reg},#8', 'subs r8,r8,#1',
                      f'bne .Lbyte_{name}_{reg}']
        lines += ['subs r5,r5,#1', f'bne .Lnext_{name}']
        if src not in seen:
            seen.add(src)
            data.append(f'values_{src}:')
            for value in values:
                high = 0xdeadbeef if src in ('f', 'i', 'ui') else value >> 32
                data.append(f'.word {value & 0xffffffff},{high}')
        rows.extend((name, value, size) for value in values)
    if mode == 'thumb':
        lines += ['vmrs r0,fpscr', 'movw r1,#2', 'movt r1,#0x0340', 'cmp r0,r1',
                  'beq .Lok', 'mov r0,#1', 'pop {r4-r8,pc}', '.Lok:']
    lines += ['mov r0,#0', 'pop {r4-r8,pc}', '.ltorg']
    return ('\n'.join(lines+data)+'\n').encode(), rows


def reference(tmp, units):
    objects = []
    for i, unit in enumerate(units):
        obj = tmp/f'unit{i}.o'
        run(CLANG+['-x', 'assembler', '-c', '-', '-o', obj], input=unit, check=True)
        objects.append(obj)
    ref = tmp/'ref'
    run(['ld.lld-19', tmp/'start.o', *objects, LIBGCC, '-o', ref], check=True)
    return run(['qemu-arm', ref], check=True, stdout=-1, timeout=15).stdout


def compare(tmp, mode):
    for suffix in ('i2fz', 'f2li', 'd2ulzx', 'ui2df'):
        text = f'.syntax unified\n.{mode}\nmain: b __aeabi_{suffix}\n'.encode()
        bad = run([tmp/'lower'], input=text, capture_output=True)
        assert bad.returncode == 1 and not bad.stdout and b'ARM line' in bad.stderr, suffix
    main, rows = driver(mode)
    units = [main, casts(mode)]
    verify_soft(tmp, mode, units, rows)
    print(mode, len(rows), 'casts across all 18 helpers matched armel libgcc, C99 and both saved ZX paths')


def verify_soft(tmp, mode, units, rows):
    expected = reference(tmp, units)
    assert len(expected) == sum(size for _, _, size in rows)
    source = b'\n'.join(units)
    code = run([tmp/'lower'], input=source, check=True, stdout=-1).stdout
    host = tmp/'host'
    run(['cc', '-std=c99', '-O2', '-x', 'c', '-', '-lm', '-o', host], input=code, check=True)
    commands = [[host]]
    for suffix, data in (('arm.s', source), ('c', code)):
        src, image = tmp/('convert.'+suffix), tmp/(suffix+'.zx')
        src.write_bytes(data)
        run([BUILD/'ziran-compile', 'build', src, '--target', 'zx', '-o', image],
            check=True, stdout=-1)
        src.unlink()
        run([BUILD.parent/'spec/zx-spec/build/zx01-check', image], check=True, stdout=-1)
        commands.append([BUILD/'ziran-run', image])
    for command in commands:
        actual = run(command, check=True, stdout=-1, timeout=30).stdout
        assert len(actual) == len(expected), (mode, command, len(actual), len(expected))
        offset = 0
        for name, value, size in rows:
            part = slice(offset, offset+size)
            assert actual[part] == expected[part], (mode, command, name, value,
                                                    expected[part].hex(), actual[part].hex())
            offset += size


if __name__ == '__main__':
    with TemporaryDirectory(prefix='arm32-soft-convert-') as folder:
        tmp = Path(folder)
        setup(tmp)
        for mode in ('arm', 'thumb'):
            compare(tmp, mode)
