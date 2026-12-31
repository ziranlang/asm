"""Check ARMv7 packed results, APSR.NZCVQ/GE and SEL on QEMU, C99 and ZX."""
from itertools import product
from pathlib import Path
from subprocess import run
from tempfile import TemporaryDirectory

from arm32 import BUILD, HERE, START
from arm32_dsp import load, signed

BAD = ('sadd8 r1,r2', 'uadd16 r0,r1,#1', 'sasx pc,r1,r2', 'shsub8 r0,pc,r2',
       'qsub16 r0,r1,r2,r3', 'sel r0,r1,pc', 'sel r0,r1', 'usub8s r1,r2,r3',
       'uqadd32 r1,r2,r3', '.thumb; sel sp,r0,r1', '.thumb; uhsax r1,r2,sp',
       'msr APSR_g,pc', 'msr APSR_nzcvqg,#0', 'msr APSR_gg,r2')


def reference(prefix, kind, a, b, flags):
    width = 8 if kind.endswith('8') else 16
    mask = (1 << width) - 1
    is_signed = not prefix.startswith('u')
    result = 0
    if kind in ('asx', 'sax'):
        b = (b >> 16) | ((b & 65535) << 16)
    for pos in range(0, 32, width):
        x, y = (a >> pos) & mask, (b >> pos) & mask
        if is_signed:
            x, y = signed(x, width), signed(y, width)
        sub = kind.startswith('sub') or kind == ('asx' if pos == 0 else 'sax')
        value = x - y if sub else x + y
        if 'q' in prefix:
            low = -(1 << (width - 1)) if is_signed else 0
            value = min(low + mask, max(low, value))
        elif 'h' in prefix:
            value //= 2
        else:
            ge = value >= 0 if is_signed or sub else value > mask
            bits = ((1 << (width // 8)) - 1) << (16 + pos // 8)
            flags = flags | bits if ge else flags & ~bits
        result |= (value & mask) << pos
    return result, flags


def cases():
    inputs = ((0x7fff8000, 0x0001ffff), (0xff00807f, 0x01ff807f),
              (0x80007fff, 0x80000001), (0xffffffff, 0xffffffff), (0, 0x00010001))
    for prefix, kind in product(('s', 'u', 'sh', 'uh', 'q', 'uq'),
                                ('add8', 'sub8', 'add16', 'sub16', 'asx', 'sax')):
        for i, (a, b) in enumerate(inputs):
            before = 0x98050000 if i % 2 else 0x600a0000
            result, flags = reference(prefix, kind, a, b, before)
            dst = ('r1', 'r2', 'r3')[i % 3]
            yield (load('r1', a) + load('r2', b) + load('r4', before) +
                   ['msr APSR_nzcvqg,r4', f'{prefix}{kind} {dst},r1,r2']), dst, result, flags
    for ge in range(16):
        # Partial status writes must preserve the other group. Exercise both
        # outcomes of a predicated operation without changing the seeded GE.
        flags = (0x48000000 if ge & 1 else 0x90000000) | (ge << 16)
        setup = load('r1', 0) + load('r2', 0) + load('r3', ge << 16)
        setup += ['msr APSR_g,r3'] + load('r4', flags & 0xf8000000) + ['msr APSR_nzcvq,r4']
        yield setup + ['it eq', 'usub8eq r1,r1,r2'], 'r1', 0, flags | (0xf0000 if ge & 1 else 0)
        # Reverse the writes and test SEL against every possible GE mask.
        setup = load('r1', flags & 0xf8000000) + ['msr APSR_nzcvq,r1']
        setup += load('r2', ge << 16) + ['msr APSR_g,r2']
        yield setup, 'r2', ge << 16, flags


def assembly(mode, rows):
    lines = ['.syntax unified', '.arch armv7-a', '.text', '.' + mode, '.global main']
    if mode == 'thumb':
        lines.append('.thumb_func')
    lines.append('main:')
    for i, (setup, dst, result, flags) in enumerate(rows, 1):
        lines += setup + ['mrs r5,APSR'] + load('r6', 0x12345678) + load('r7', 0xabcdef90)
        lines += ['sel r6,r6,r7', 'mrs r8,APSR', f'movw r0,#{i}']
        mask = sum(255 << (8 * j) for j in range(4) if flags & (1 << (16 + j)))
        selected = (0x12345678 & mask) | (0xabcdef90 & ~mask)
        # QEMU's MRS also exposes the user mode bits below APSR.GE.
        lines += ['lsr r5,r5,#16', 'lsr r8,r8,#16']
        for reg, expected in ((dst, result), ('r5', flags >> 16), ('r6', selected), ('r8', flags >> 16)):
            lines += load('r9', expected) + [f'cmp {reg},r9', 'bne .Lbad']
    return '\n'.join(lines + ['movw r0,#73', '.Lbad:', 'bx lr', '']).encode()


def check(tmp, lowerer, *, via_c=False):
    run(['clang-19', '--target=armv7-linux-gnueabi', '-x', 'assembler', '-c', '-',
         '-o', tmp / 'start.o'], input=START, check=True)
    for bad in BAD:
        proc = run([lowerer], input=bad.encode(), capture_output=True)
        if proc.returncode != 1 or b'ARM line' not in proc.stderr or proc.stdout:
            raise RuntimeError((bad, proc))
    tests = list(cases())
    for mode in ('arm', 'thumb'):
        for i in range(0, len(tests), 8):
            rows = tests[i:i + 8]
            src = tmp / 'input.arm.s'
            src.write_bytes(assembly(mode, rows))
            obj, ref, host, image = (tmp / name for name in ('test.o', 'ref', 'host', 'test.zx'))
            run(['clang-19', '--target=armv7-linux-gnueabi', '-c', src, '-o', obj], check=True)
            run(['ld.lld-19', '-m', 'armelf_linux_eabi', tmp / 'start.o', obj, '-o', ref], check=True)
            code = run([lowerer], input=src.read_bytes(), stdout=-1, check=True).stdout
            run(['cc', '-std=c99', '-x', 'c', '-', '-o', host], input=code, check=True)
            if via_c:
                src.unlink()
                src = tmp / 'input.c'
                src.write_bytes(code)
            run([BUILD / 'ziran-compile', 'build', src, '--target', 'zx', '-o', image],
                check=True, stdout=-1)
            src.unlink()
            run([BUILD.parent / 'spec/zx-spec/build/zx01-check', image], check=True, stdout=-1)
            for command in (['qemu-arm', ref], [host], [BUILD / 'ziran-run', image]):
                proc = run(command, capture_output=True, timeout=8)
                if (proc.returncode, proc.stdout, proc.stderr) != (73, b'', b''):
                    raise RuntimeError((mode, i, command, proc, rows[proc.returncode-1:proc.returncode]))
            image.unlink()
    print(f'{2 * len(tests)} ARM/Thumb parallel results, NZCVQ/GE and SEL matched QEMU, '
          f'host C99 and saved ZX via {"C99" if via_c else "assembly"}; {len(BAD)} invalid forms rejected')


if __name__ == '__main__':
    with TemporaryDirectory(prefix='arm32-parallel-') as folder:
        tmp = Path(folder)
        lowerer = tmp / 'lower'
        run(['cc', '-std=c99', '-Wall', '-Wextra', '-Werror', HERE / 'arm32.c', '-o', lowerer], check=True)
        check(tmp, lowerer)
