"""Link unmodified GNU and LLVM ARM PIC output in both instruction sets."""
from os import environ
from pathlib import Path
from subprocess import run
from tempfile import TemporaryDirectory

from arm32_got import MAIN, PROVIDER, compile_unit, setup
from arm32_units import verify

VISIT = '''
extern unsigned data[], *cursor, (*handler)(unsigned), step(unsigned);
static volatile unsigned bias=31;
unsigned visit(unsigned x){
    if(handler!=step)return 229;
    if(cursor!=data+1 && cursor!=data+2)return 231;
    unsigned v=handler(x)+bias;
    *cursor=v;
    return v;
}
'''


def gcc(mode, source, opt):
    compiler = environ.get('ARM_GCC', 'arm-linux-gnueabihf-gcc')
    return run([compiler, '-march=armv7-a', '-mfloat-abi=soft', '-m' + mode,
                opt, '-ffreestanding', '-fPIC', '-S', '-x', 'c', '-', '-o', '-'],
               input=source.encode(), check=True, stdout=-1).stdout


def suite(tmp):
    setup(tmp)
    count = 0
    for mode, other in [('arm', 'thumb'), ('thumb', 'arm')]:
        for opt in ('-O0', '-O2', '-Os'):
            for mask in (1, 2, 3, 4, 5, 6):
                units = []
                for i, src in enumerate((MAIN, VISIT, PROVIDER)):
                    use_gcc = bool(mask & (1 << i))
                    src = src.replace('(*handler)', '(*volatile handler)')
                    text = gcc(mode, src, opt) if use_gcc else compile_unit(other, src, opt)
                    if i < 2:
                        assert (b'(GOT)' if use_gcc else b'(GOT_PREL)') in text
                    if i == 1:
                        assert b'blx' in text
                        if use_gcc and opt != '-O0':
                            assert b'.LANCHOR0' in text
                    units.append(text)
                count += verify(tmp, units, [0, 1, 31, 128, 255])
    print(f'{count} GCC/Clang PIC cases matched QEMU, C99 and both saved ZX paths')


if __name__ == '__main__':
    with TemporaryDirectory(prefix='arm32-gcc-pic-') as folder:
        suite(Path(folder))
