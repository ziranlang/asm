"""Compare Clang's 128-bit division imports to AArch64 libgcc under QEMU."""
import os
from pathlib import Path
import runpy
import signal
import tempfile

units = runpy.run_path(str(Path(__file__).with_name('arm64-units.py')))
fx = units['fx']
compile_unit = units['compile_unit']
HEADER = b'''
typedef unsigned __int128 U;
typedef __int128 I;
'''
OPS = HEADER + b'''
U quotient(U a,U b) {return a/b;}
U residue(U a,U b) {return a%b;}
I signed_quotient(I a,I b) {return a/b;}
I signed_residue(I a,I b) {return a%b;}
'''
CLIENT = HEADER + b'''
extern U quotient(U,U), residue(U,U);
extern I signed_quotient(I,I), signed_residue(I,I);
extern const U inputs[][2];
U calc(unsigned i,unsigned op) {
    U a=inputs[i][0], b=inputs[i][1];
    switch(op) {
        case 0: return quotient(a,b);
        case 1: return residue(a,b);
        case 2: return signed_quotient(a,b);
        default: return signed_residue(a,b);
    }
}
'''
CASES = [(0, 1), (37, 111), (-1, 7), (1 << 127, 1), (1 << 127, -3),
         ((1 << 127)-1, -1), (1 << 64, 3), (-(1 << 64), (1 << 64)-1),
         (-37, -5), (37, -5), (-37, 5), (-1, 1 << 127), (1 << 127, 1 << 127),
         ((1 << 120)+97, (1 << 65)+19), (-(1 << 119)+9, -(1 << 67)+1),
         (0xfedcba98765432100123456789abcdef, 0xfedcba9876543211)]


def literal(x):
    mask = (1 << 64)-1
    return f'(((U){(x>>64)&mask}UL<<64)|{x&mask}UL)'


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='arm64-divti-') as folder:
        tmp = Path(folder)
        lower = fx['lower_driver'](tmp)
        archive = Path(os.environ.get('AARCH64_LIBGCC', '/usr/lib/gcc-cross/aarch64-linux-gnu/14/libgcc.a'))
        if not archive.is_file():
            raise RuntimeError('Set AARCH64_LIBGCC to the cross compiler libgcc.a')
        data = 'const U inputs[][2]={' + ','.join(
            '{'+literal(a)+','+literal(b)+'}' for a,b in CASES) + '};'
        table = compile_unit(HEADER+data.encode())
        code = compile_unit(OPS)
        for name in (b'__udivti3', b'__umodti3', b'__divti3', b'__modti3'):
            assert b'bl\t'+name in code
        probes = [f'mov w0,#{i}; mov w1,#{op}; bl calc; cmp x0,#0; fmov d0,x0; mov v0.d[1],x1'
                  for i in range(len(CASES)) for op in range(4)]
        main, _ = fx['observations'](probes, '\n.text\n', '')
        units['verify'](tmp, lower, [main, compile_unit(CLIENT), code, table], probes,
                        archives=[archive])
        for body in ('bl __divti4', 'bl __udivti3,x1', '.data\n.xword __modti3+4'):
            units['reloc']['reject'](lower, body)
        saved = runpy.run_path(str(Path(__file__).with_name('arm64-atomic.py')))['saved']
        for name in ('__divti3', '__umodti3'):
            if saved(tmp, 'mov x0,#17; b '+name).returncode != -signal.SIGABRT:
                raise RuntimeError(f'zero divisor accepted by {name}')
