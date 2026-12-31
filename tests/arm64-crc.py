"""AArch64 scalar CRC32 and CRC32C, including Clang ACLE output."""
from pathlib import Path
import runpy
import tempfile

fx = runpy.run_path(str(Path(__file__).with_name('arm64-fp-extra.py')))
fx['CLANG'].append('-march=armv8-a+crc')
SOURCE = b'''
#include <arm_acle.h>
unsigned update(unsigned c, unsigned long x) {
    return __crc32cd(__crc32d(c,x),x);
}
'''


def workload():
    asm = fx['checked'](*fx['CLANG'], '-O2', '-ffreestanding', '-S', '-x', 'c', '-',
                        '-o', '-', data=SOURCE).decode()
    if not all(f'\t{op}\t' in asm for op in ('crc32x', 'crc32cx')):
        raise RuntimeError('missing Clang CRC instructions')
    probes = []
    constant = fx['fixture']['constant']
    for seed, value in [(0, 0), (0, 1), (-1, -1), (0xabcdef01, 0x0123456789abcdef),
                        (0x80000000, 1 << 63), (-1, 0x3837363534333231)]:
        setup = '; '.join(constant('x0', seed) + constant('x1', value)) + '; cmp x0,x1; '
        for prefix in ('crc32', 'crc32c'):
            for suffix in 'bhwx':
                src = 'x1' if suffix == 'x' else 'w1'
                op = prefix + suffix
                probes.append(setup + f'{op} w0,w0,{src}; fmov d0,x0; ins v0.d[1],x1')
                probes.append(setup + f'{op} w1,w0,{src}; fmov d0,x1; ins v0.d[1],x0')
        probes.append(setup + 'bl update; fmov d0,x0')
    probes.append('mov x3,#-1; crc32cx wzr,w3,x3; crc32w w3,wzr,wzr; fmov d0,x3')
    source, probes = fx['observations'](probes, '\n.text\n', asm)
    return source.replace(b'.arch armv8-a\n', b'.arch armv8-a+crc\n'), probes


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='arm64-crc-') as folder:
        tmp = Path(folder)
        lower = fx['lower_driver'](tmp)
        fx['reject_forms'](lower, [
            'crc32x w1,w2,w3', 'crc32cw x0,w1,w2', 'crc32cb w1,x2,w3', 'crc32h w0,w1,x2',
            'crc32cx w0,w1,sp', 'crc32b wsp,w1,w2', 'crc32w w1,w2,#1', 'crc32ch w1,w2'], '')
        fx['verify'](tmp, True, lower, *workload())
