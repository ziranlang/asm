"""Clang 19 FP/NEON vs in-memory AArch64 lowering, C99 and saved ZX."""
from pathlib import Path
import runpy
import tempfile

from portable import COMPILER, READER, RUNNER, run

HERE = Path(__file__).resolve().parent
MODULE = HERE.parent
fixture = runpy.run_path(str(HERE / 'arm64-conditions.py'))
CLANG = ['clang-19', '--target=aarch64-linux-gnu']
SOURCE = b'''
typedef float V __attribute__((vector_size(16)));
float clip(float x, float a, float b) {
    return __builtin_fminf(__builtin_fmaxf(x,a),b);
}
void scale(V *out, const V *in, float k) {
    *out = __builtin_elementwise_max(*in*k, in[1]);
}
double gain(double x) { return x * 0.9123456789; }
float sum(V v) { return (v[0]+v[1]) + (v[2]+v[3]); }
'''
DATA = '''
.section .rodata
.p2align 4
values:
.word 0xc0200000,0x3fc00000,0x40400000,0x41200000
.word 0x3f000000,0xbf000000,0xc0800000,0x40000000
zeros:
.word 0x80000000,0,0x7fc00041,0x7f800033
.word 0,0x80000000,0x40800000,0xffc00044
nan64:
.xword 0x7ff8000000000042,0x7ff0000000000023
.xword 0xfff8000000000099,0x3ff0000000000000
wide:
.xword 0x4014000000000000,0xbff4000000000000
.xword 0x4004000000000000,0x4010000000000000
special:
.xword 0x7ff0000000000000,0xfff0000000000000
.xword 0,0x8000000000000000
.text
'''


def checked(*args, data=b''):
    p = run(*args, input=data)
    if p.returncode or p.stderr:
        raise RuntimeError(f'{args}: exit {p.returncode}: {p.stderr[:700]!r}')
    return p.stdout


def lower_driver(tmp):
    # Only the translation unit fed to cc has the proposed integration hooks.
    # Use the register and IEEE helpers verbatim from the owning module.
    prelude = '#include <math.h>\n#define ZIRAN_ASM_ARM64_VECTOR 1\n'
    for path in ('portable_lanes.inc', 'portable_float.inc'):
        prelude += (MODULE / path).read_text().split('\n\n', 1)[0] + '\n'
    core = (MODULE / 'arm64.inc').read_text()
    if '#include "arm64_fp_extra.inc"' not in core:
        include = '#include "arm64_vector.inc"'
        call = 'int vector_result = a64_vector(u, op, v, n);'
        if core.count(include) != 1 or core.count(call) != 1:
            raise RuntimeError('Review AArch64 dispatch before injecting the test hook')
        core = core.replace(include, include + '\n#include "arm64_fp_extra.inc"')
        core = core.replace(call, '''int vector_result = a64_fp_extra(u, op, v, n);
  if (vector_result < 0) vector_result = a64_vector(u, op, v, n);''')
    driver = (HERE / 'arm64.c').read_text().replace('#include "../arm64.inc"', core)
    lower = tmp / 'lower'
    checked('cc', '-std=c99', '-Wall', '-Wextra', '-Werror', '-I', MODULE, '-x', 'c', '-',
            '-lm', '-o', lower, data=(prelude + driver).encode())
    return lower


def workload():
    asm = checked(*CLANG, '-O3', '-mcmodel=tiny', '-ffp-contract=off', '-S', '-x', 'c',
                  '-', '-o', '-', data=SOURCE).decode()
    for token in ('fminnm\ts', 'fmaxnm\tv', 'ldp\tq', 'str\tq', 'fmul\tv', '.s[0]',
                  'ldr\td1, .LCPI', 'faddp\ts'):
        if token not in asm:
            raise RuntimeError(f'Clang no longer emitted {token}')
    probes = [
        'ldr s0,values; ldr s1,values+4; ldr s2,values+8; bl clip',
        'ldr d0,wide; bl gain', 'ldr q0,values; bl sum',
        'sub sp,sp,#16; mov x0,sp; adr x1,values; ldr s0,values; bl scale; ldr q0,[sp],#16',
        'ldr q0,values; fmul v0.4s,v0.4s,v0.s[3]',
        'ldr q0,values; fmul s0,s0,v0.s[2]',
        'ldr q0,values; fmul v0.2s,v0.2s,v0.s[3]',
        'ldr q0,nan64; ldr q1,nan64+16; fminnm d0,d0,d1',
        'ldr q0,wide; fmul d0,d0,v0.d[1]',
        'ldr q0,special; fmul v0.2d,v0.2d,v0.d[1]',
        'ldr q0,special; faddp d0,v0.2d',
        'ldr q0,special; ldr q1,special+16; fmul v0.2d,v0.2d,v1.d[1]',
    ]
    for label, shape in [('values', '4s'), ('zeros', '4s'), ('zeros', '2s'),
                         ('wide', '2d'), ('special', '2d'), ('nan64', '2d')]:
        load = f'ldr q0,{label}; ldr q1,{label}+16; '
        for op in ('fmin', 'fmax', 'fminnm', 'fmaxnm', 'faddp', 'fminp', 'fmaxp', 'fminnmp', 'fmaxnmp'):
            probes.append(load + f'{op} v0.{shape},v0.{shape},v1.{shape}')
        for op in ('fminp', 'fmaxp', 'fminnmp', 'fmaxnmp'):
            probes.append(load + f'{op} {shape[1]}0,v0.2{shape[1]}')
    lines = [fixture['START'], 'mov x4,#0xb0000000', 'msr nzcv,x4']
    for probe in probes:
        # Observe the entire destination including cleared upper lanes, plus NZCV.
        lines.extend(probe.split('; '))
        lines.extend(['str q0,[sp,#-16]!', 'ldr x0,[sp]', 'bl observe',
                      'ldr x0,[sp,#8]', 'bl observe', 'add sp,sp,#16'])
    return ('\n'.join(lines) + fixture['END'] + DATA + asm).encode(), probes


def rejections(lower):
    bad = ['ldr b0,values', 'ldr h0,values', 'ldr v0.4s,values', 'str q0,values',
           'faddp d0,v1.2s', 'fmaxp s0,v1.4s', 'fminnmp v0.2s,v1.4s,v2.4s',
           'fmaxnm v0.4s,v1.4s,v2.2s', 'fmin s0,d1,d2', 'fmul v0.4s,v1.4s,v2.s[4]',
           'fmul s0,s1,v2.d[1]', 'fmul v0.2d,v1.2d,v2.d[2]']
    for op in bad:
        source = ('.text\nmain:\n' + op + '\nret\n' + DATA).encode()
        native = run(*CLANG, '-c', '-x', 'assembler', '-', '-o', '/dev/null', input=source)
        if native.returncode != 1 or b':3:' not in native.stderr:
            raise RuntimeError(f'Clang did not reject {op}: {native.stderr!r}')
        result = run(lower, input=source)
        if result.returncode != 1 or result.stdout or b'AArch64 line 3:' not in result.stderr:
            raise RuntimeError(f'lowerer did not reject {op}: {result.stderr!r}')
    print(f'{len(bad)} invalid forms rejected by Clang and the lowerer')


def main(tmp):
    lower = lower_driver(tmp)
    rejections(lower)
    source, probes = workload()
    native, host = tmp / 'native', tmp / 'host'
    checked(*CLANG, '-nostdlib', '-static', '-fuse-ld=lld-19', '-x', 'assembler', '-',
            '-o', native, data=source + b'\n.text\n' + fixture['LINUX'].encode())
    expected = checked('qemu-aarch64', native)
    if len(expected) != 18*len(probes):
        raise RuntimeError(f'QEMU emitted {len(expected)} bytes for {len(probes)} probes')
    c = checked(lower, data=source)
    checked('cc', '-std=c99', '-O2', '-x', 'c', '-', '-lm', '-o', host, data=c)
    src, image = tmp / 'fp.c', tmp / 'fp.zx'
    src.write_bytes(c)
    checked(COMPILER, 'build', src, '--target', 'zx', '-o', image)
    src.unlink()
    checked(READER, image)
    for name, output in [('C99', checked(host)), ('saved ZX', checked(RUNNER, image))]:
        if len(output) != len(expected):
            raise RuntimeError(f'{name}: got {len(output)} bytes, expected {len(expected)}')
        for i, probe in enumerate(probes):
            span = slice(18*i, 18*i+18)
            if output[span] != expected[span]:
                raise RuntimeError(f'{name}: {probe}: {output[span].hex()} != {expected[span].hex()}')
        print(f'{name}: {len(probes)} complete Q0 and NZCV observations matched qemu-aarch64')


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='arm64-fp-extra-') as folder:
        main(Path(folder))
