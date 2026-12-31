"""CSSC architectural oracle. QEMU 10.0.13 lacks these scalar instructions."""
from pathlib import Path
import runpy
import tempfile

from portable import COMPILER, READER, RUNNER, run

fx = runpy.run_path(str(Path(__file__).with_name('arm64-fp-extra.py')))
fixture = fx['fixture']
checked = fx['checked']
clang = fx['CLANG']
clang.append('-march=armv8.9-a+cssc')
SOURCE = b'''
unsigned long count(unsigned long x) { return __builtin_popcountl(x); }
long clamp(long x) { return x > 127 ? 127 : x < -128 ? -128 : x; }
'''


def cases(bits):
    p = fixture['Program']()
    r = 'w' if bits == 32 else 'x'
    top = 1 << (bits-1)
    mask = 2*top-1
    high = 0xa5a5a5a500000000 if bits == 32 else 0

    def case(op, a, b, result):
        flags = len(p.samples) % 16
        p.case(op, high | (a & mask), high | (b & mask), flags, result & mask, flags)

    values = [0, 1, 2, 127, 128, 255, 256, top-1, top, top+1, mask-127, mask-1, mask,
              0xaaaaaaaaaaaaaaaa & mask, 0x5555555555555555 & mask]
    for a in values:
        signed = fixture['signed'](a, bits)
        case(f'abs {r}0,{r}2', a, 0, abs(signed))
        case(f'cnt {r}0,{r}2', a, 0, a.bit_count())
        case(f'ctz {r}0,{r}2', a, 0, (a & -a).bit_length()-1 if a else bits)
        if bits == 64:
            case('mov x0,x2; bl count', a, 0, a.bit_count())
            case('mov x0,x2; bl clamp', a, 0, min(127, max(-128, signed)))
    for op, choose in [('smin', min), ('smax', max), ('umin', min), ('umax', max)]:
        signed = op.startswith('s')
        bounds = [-128, -1, 0, 127] if signed else [0, 1, 128, 255]
        for i, a in enumerate(values):
            b = values[-1-i]
            x = fixture['signed'](a, bits) if signed else a
            y = fixture['signed'](b, bits) if signed else b
            case(f'{op} {r}3,{r}2,{r}3; mov x0,x3', a, b, choose(x, y))
            imm = bounds[i % len(bounds)]
            case(f'{op} {r}2,{r}2,#{imm}; mov x0,x2', a, 0, choose(x, imm))
        case(f'{op} {r}0,{r}zr,{r}zr', 0, 0, 0)
        case(f'{op} {r}zr,{r}2,{r}3; mov x0,xzr', 1, 2, 0)
    case(f'ctz {r}0,{r}zr', 0, 0, bits)
    case(f'abs {r}2,{r}2; mov x0,x2', top, 0, top)
    case(f'cnt {r}2,{r}2; mov x0,x2', mask, 0, bits)
    return p


def verify(tmp, lower, bits, asm):
    p = cases(bits)
    source = (fixture['START'].replace('armv8-a', 'armv8.9-a+cssc') + '\n'.join(p.lines)
              + fixture['END'] + asm).encode()
    checked(*clang, '-c', '-x', 'assembler', '-', '-o', tmp / 'cssc.o', data=source)
    c = checked(lower, data=source)
    host = tmp / 'host'
    checked('cc', '-std=c99', '-x', 'c', '-', '-lm', '-o', host, data=c)
    p.verify('C99', run(host))
    for suffix, data in [('c', c), ('aarch64.s', source)]:
        src, image = tmp / ('cssc.' + suffix), tmp / (suffix + '.zx')
        src.write_bytes(data)
        checked(COMPILER, 'build', src, '--target', 'zx', '-o', image)
        src.unlink()
        checked(READER, image)
        p.verify(suffix + '/saved ZX', run(RUNNER, image))
    print(f'CSSC {bits}: {len(p.samples)} X0/NZCV results matched Python in C99 and both saved ZX paths')


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='arm64-cssc-') as folder:
        tmp = Path(folder)
        lower = fx['lower_driver'](tmp)
        fx['reject_forms'](lower, [
            'abs x0,w1', 'abs sp,x1', 'cnt w1,x2', 'cnt x0,#1', 'ctz w0,wsp', 'ctz x0,x1,x2',
            'smin w1,w2,#-129', 'smax x0,x1,#128', 'umin x0,x1,#-1', 'umax w0,w1,#256',
            'smin x0,x1,w2', 'umin w0,w1,x2', 'umax wsp,w1,w2', 'smax x0,x1,sp'], '')
        asm = checked(*clang, '-ffreestanding', '-O2', '-S', '-x', 'c', '-', '-o', '-', data=SOURCE).decode()
        if not all(f'\t{op}\t' in asm for op in ('cnt', 'smin', 'smax')):
            raise RuntimeError('missing Clang CSSC operations')
        for bits in (32, 64):
            verify(tmp, lower, bits, asm)
