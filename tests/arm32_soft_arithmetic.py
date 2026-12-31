"""Check core-register soft arithmetic and APSR results against armel libgcc."""
from pathlib import Path
from random import Random
from tempfile import TemporaryDirectory

from arm32_abi import setup
from arm32_soft_convert import verify_soft


def pairs(width):
    frac = 23 if width == 32 else 52
    sign = 1 << (width-1)
    inf = sign - (1 << frac)
    one = inf >> 1
    values = [0, 1, (1 << frac)-1, 1 << frac, one, one+1, one+(1 << frac),
              inf-1, inf, inf+1, inf+(1 << (frac-1))+123]
    values += [sign | x for x in values]
    half_ulp = one - ((frac+1) << frac)
    ties = [(one+i, half_ulp+j) for i in (0, 1) for j in (-1, 0, 1)]
    rng = Random(734)
    return (ties + [(x, y) for x in values for y in values] +
            [(rng.getrandbits(width), rng.getrandbits(width)) for _ in range(64)])


def driver(mode):
    lines = ['.syntax unified', '.text', '.'+mode, '.global main', '.type main,%function',
             'main:', 'push {r4-r8,lr}']
    if mode == 'thumb':
        lines += ['.fpu neon', 'movw r0,#2', 'movt r0,#0x0340', 'vmsr fpscr,r0']
    data = ['.data', '.balign 8']
    rows = []
    for kind, width in [('f', 32), ('d', 64)]:
        cases = pairs(width)
        data.append(f'values_{kind}:')
        for x, y in cases:
            words = [x, y] if width == 32 else [x, x >> 32, y, y >> 32]
            data.append('.word '+','.join(str(w & 0xffffffff) for w in words))
        ops = [kind+op for op in ('add', 'sub', 'rsub', 'mul', 'div', 'neg',
                                  'cmpeq', 'cmplt', 'cmple', 'cmpge', 'cmpgt', 'cmpun')]
        ops += ['c'+kind+op for op in ('cmpeq', 'cmple', 'rcmple')]
        for name in ops:
            size = 1 if 'cmp' in name else width//8
            regs = 'r0,r1' if width == 32 else 'r0-r3'
            lines += [f'ldr r4,=values_{kind}', f'movw r5,#{len(cases)}', f'.Lnext_{name}:',
                      f'ldmia r4!,{{{regs}}}', f'bl __aeabi_{name}']
            if name.startswith('c'):
                lines += ['mrs r0,apsr', 'lsr r0,r0,#28']
            if size == 1:
                lines += ['bl putchar']
            else:
                lines += ['mov r6,r0', 'mov r7,r1', 'bl bytes']
                if size == 8:
                    lines += ['mov r6,r7', 'bl bytes']
            lines += ['subs r5,r5,#1', f'bne .Lnext_{name}']
            rows.extend((name, (x, y), size) for x, y in cases)
    if mode == 'thumb':
        lines += ['vmrs r0,fpscr', 'movw r1,#2', 'movt r1,#0x0340', 'cmp r0,r1',
                  'beq .Lok', 'mov r0,#1', 'pop {r4-r8,pc}', '.Lok:']
    lines += ['mov r0,#0', 'pop {r4-r8,pc}', '.type bytes,%function', 'bytes:',
              'push {r8,lr}', 'mov r8,#4', '.Lbyte:', 'and r0,r6,#255', 'bl putchar',
              'lsr r6,r6,#8', 'subs r8,r8,#1', 'bne .Lbyte', 'pop {r8,pc}', '.ltorg']
    return ('\n'.join(lines+data)+'\n').encode(), rows


if __name__ == '__main__':
    with TemporaryDirectory(prefix='arm32-soft-arithmetic-') as folder:
        tmp = Path(folder)
        setup(tmp)
        for mode in ('arm', 'thumb'):
            source, rows = driver(mode)
            verify_soft(tmp, mode, [source], rows)
            print(mode, len(rows), 'results across 30 helpers matched armel libgcc, C99 and both saved ZX paths')
