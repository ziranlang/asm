"""Execute optimized and unoptimized Clang AArch64 relative switch tables."""
from pathlib import Path
import runpy
import tempfile

reloc = runpy.run_path(str(Path(__file__).with_name('arm64-relocations.py')))
fx = reloc['fx']
SOURCE = ('long jump(int x, long a) { switch (x) {\n' + ''.join(
    f'case {i}: return (a*{3+6*i}) ^ {17*i};\n' for i in range(16)) +
    'default: return -99; } }').encode()


def workload(opt):
    asm = fx['checked'](*fx['CLANG'], opt, '-ffreestanding', '-S', '-x', 'c', '-', '-o', '-',
                        data=SOURCE).decode()
    expected = '.byte\t(.LBB' if opt == '-O2' else '.word\t.LBB'
    if asm.count(expected) != 16 or '\tbr\t' not in asm:
        raise RuntimeError(f'expected a 16-way Clang jump table at {opt}')
    probes = [f'mov w0,#{i}; mov x1,#{a}; bl jump; fmov d0,x0'
              for i in range(-1, 17) for a in (-123, 77)]
    # Backward signed offsets, plus a compressed halfword table.
    tail = '''
.text
before:
    mov x0,#37
    ret
base:
    mov x0,#99
    ret
after:
    mov x0,#46
    ret
.section .rodata
.p2align 2
deltas: .word before-base, after-base
counts: .hword (after-before)>>2, (base-before)>>2
.text
'''
    for i in (0, 1):
        probes.append(f'mov w3,#{i}; adr x4,deltas; ldrsw x5,[x4,w3,uxtw #2]; '
                      'adr x6,base; add x6,x6,x5; blr x6; fmov d0,x0')
        probes.append(f'mov x3,#{i}; adr x4,counts; ldrh w5,[x4,x3,lsl #1]; '
                      'adr x6,before; add x6,x6,x5,lsl #2; blr x6; fmov d0,x0')
    return fx['observations'](probes, tail, asm)


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='arm64-switch-') as folder:
        tmp = Path(folder)
        lower = fx['lower_driver'](tmp)
        for expr in ('(main-missing)>>2', '(missing-main)>>2', '(main-main)>>9', '(main-data)>>2'):
            reloc['reject'](lower, '.data\ndata: .word ' + expr)
        for opt in ('-O0', '-O2'):
            fx['verify'](tmp, True, lower, *workload(opt))
