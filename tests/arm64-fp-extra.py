"""Clang 19 FP/NEON vs production AArch64 lowering, C99 and saved ZX."""
import argparse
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
    lower = tmp / 'lower'
    checked('cc', '-std=c99', '-Wall', '-Wextra', '-Werror', '-DA64_TEST_MODULE',
            '-ffunction-sections', '-Wl,--gc-sections', HERE / 'arm64.c', MODULE / 'ziran_asm.c',
            '-lm', '-o', lower)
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
    return observations(probes, DATA, asm)


def observations(probes, data, asm):
    lines = [fixture['START'], 'mov x4,#0xb0000000', 'msr nzcv,x4']
    for probe in probes:
        # Observe the entire destination including cleared upper lanes, plus NZCV.
        lines.extend(probe.split('; '))
        lines.extend(['str q0,[sp,#-16]!', 'ldr x0,[sp]', 'bl observe',
                      'ldr x0,[sp,#8]', 'bl observe', 'add sp,sp,#16'])
    return ('\n'.join(lines) + fixture['END'] + data + asm).encode(), probes


def rejections(lower):
    bad = ['ldr b0,values', 'ldr h0,values', 'ldr v0.4s,values', 'str q0,values',
           'faddp d0,v1.2s', 'fmaxp s0,v1.4s', 'fminnmp v0.2s,v1.4s,v2.4s',
           'fmaxnm v0.4s,v1.4s,v2.2s', 'fmin s0,d1,d2', 'fmul v0.4s,v1.4s,v2.s[4]',
           'fmul s0,s1,v2.d[1]', 'fmul v0.2d,v1.2d,v2.d[2]']
    reject_forms(lower, bad, DATA)


def reject_forms(lower, bad, data):
    for op in bad:
        source = ('.text\nmain:\n' + op + '\nret\n' + data).encode()
        native = run(*CLANG, '-c', '-x', 'assembler', '-', '-o', '/dev/null', input=source)
        if native.returncode != 1 or b':3:' not in native.stderr:
            raise RuntimeError(f'Clang did not reject {op}: {native.stderr!r}')
        result = run(lower, input=source)
        if result.returncode != 1 or result.stdout or b'AArch64 line 3:' not in result.stderr:
            raise RuntimeError(f'lowerer did not reject {op}: {result.stderr!r}')
    print(f'{len(bad)} invalid forms rejected by Clang and the lowerer')


def main(tmp, direct):
    lower = lower_driver(tmp)
    rejections(lower)
    verify(tmp, direct, lower, *workload())


def verify(tmp, direct, lower, source, probes):
    native, host = tmp / 'native', tmp / 'host'
    checked(*CLANG, '-nostdlib', '-static', '-fuse-ld=lld-19', '-x', 'assembler', '-',
            '-o', native, data=source + b'\n.text\n' + fixture['LINUX'].encode())
    expected = checked('qemu-aarch64', native)
    if len(expected) != 18*len(probes):
        raise RuntimeError(f'QEMU emitted {len(expected)} bytes for {len(probes)} probes')
    c = checked(lower, data=source)
    checked('cc', '-std=c99', '-O2', '-x', 'c', '-', '-lm', '-o', host, data=c)
    def saved(suffix, data):
        src, image = tmp / ('fp.' + suffix), tmp / (suffix + '.zx')
        src.write_bytes(data)
        checked(COMPILER, 'build', src, '--target', 'zx', '-o', image)
        src.unlink()
        checked(READER, image)
        return checked(RUNNER, image)

    outputs = [('C99', checked(host)), ('C99 / saved ZX', saved('c', c))]
    if direct:
        outputs.append(('AArch64 / saved ZX', saved('aarch64.s', source)))
    for name, output in outputs:
        if len(output) != len(expected):
            raise RuntimeError(f'{name}: got {len(output)} bytes, expected {len(expected)}')
        for i, probe in enumerate(probes):
            span = slice(18*i, 18*i+18)
            if output[span] != expected[span]:
                raise RuntimeError(f'{name}: {probe}: {output[span].hex()} != {expected[span].hex()}')
        print(f'{name}: {len(probes)} complete Q0 and NZCV observations matched qemu-aarch64')


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--module-only', action='store_true',
                        help='test the module and its C99 output before rebuilding the SDK frontend')
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='arm64-fp-extra-') as folder:
        main(Path(folder), not args.module_only)
