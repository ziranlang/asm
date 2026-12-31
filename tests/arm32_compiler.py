"""Exercise actual Clang instruction selection against independent source oracles."""
from pathlib import Path
from subprocess import run
from tempfile import TemporaryDirectory

from arm32 import BUILD, HERE, START

CLANG = ['clang-19', '--target=armv7-linux-gnueabi', '-mcpu=cortex-a9']
PREFETCH = b'''
extern int getchar(void);
int main(void) {
    unsigned x = getchar() & 15;
    int b[32];
    __builtin_prefetch(b + 16 + x, 1, 3);
    __builtin_prefetch(b + 5, 0, 1);
    __builtin_prefetch(b + 16 - x);
    return x + 3;
}
'''
BAD = ('pld r0', 'pld [r0 #4]', 'pldw [r0]!', 'pli [r0],#4', 'pld [r1,#4096]', 'pld [r0,pc]',
       'pld [r0,r1,lsl #32]', 'pld [r0 r1]', 'pldeq [r0]', 'pld [r0,,r1]',
       '.thumb; pld [r0,#-256]', '.thumb; pldw [r0,-r1]', '.thumb; pli [r0,r1,lsl #4]')


def check(tmp, mode, text, expected):
    src = tmp / f'{mode}.arm.s'
    src.write_bytes(text)
    obj, ref, host, image = (tmp / name for name in ('a.o', 'ref', 'host', 'saved.zx'))
    run(CLANG + ['-c', src, '-o', obj], check=True)
    run(['ld.lld-19', '-m', 'armelf_linux_eabi', tmp / 'start.o', obj, '-o', ref], check=True)
    code = run([tmp / 'lower'], input=text, check=True, stdout=-1).stdout
    run(['cc', '-std=c99', '-x', 'c', '-', '-o', host], input=code, check=True)
    run([BUILD / 'ziran-compile', 'build', src, '--target', 'zx', '-o', image],
        check=True, stdout=-1)
    src.unlink()
    run([BUILD.parent / 'spec/zx-spec/build/zx01-check', image], check=True, stdout=-1)
    for data, value in expected.items():
        for cmd in (['qemu-arm', ref], [host], [BUILD / 'ziran-run', image]):
            proc = run(cmd, input=data, capture_output=True, timeout=5)
            assert (proc.returncode, proc.stdout, proc.stderr) == (value, b'', b''), (cmd, data, proc)
    image.unlink()


def compile_c(mode, opt, source, pic='-fPIC'):
    return run(CLANG + ['-m' + mode, opt, pic, '-S', '-x', 'c', '-', '-o', '-'],
               input=source, check=True, stdout=-1).stdout


def suite(tmp):
    run(CLANG + ['-x', 'assembler', '-c', '-', '-o', tmp / 'start.o'], input=START, check=True)
    run(['cc', '-std=c99', '-Wall', '-Wextra', '-Werror', HERE / 'arm32.c',
         '-o', tmp / 'lower'], check=True)
    for statement in BAD:
        bad = run([tmp / 'lower'], input=f'main: {statement}; bx lr'.encode(), capture_output=True)
        assert bad.returncode == 1 and b'ARM line' in bad.stderr and not bad.stdout, statement
    for mode in ('arm', 'thumb'):
        for opt in ('-O2', '-Oz'):
            text = compile_c(mode, opt, PREFETCH)
            assert b'\tpldw\t' in text and b'\tpld\t' in text
            check(tmp, mode, text, {bytes([x]): (x & 15) + 3 for x in (0, 7, 255)})
        # An out-of-range cache hint must not access the ZX byte array or change C.
        text = f'''.syntax unified
.global main
.{mode}
{'.thumb_func' if mode == 'thumb' else ''}
main:
    mvn r1,#0
    cmp r1,#1
    pli [r1]
    pld [r1,#-8]
    movw r0,#71
    adc r0,r0,#1
    bx lr
'''
        check(tmp, mode, text.encode(), {b'': 73})
    print(f'ARM and Thumb compiler checks matched QEMU, C99 and saved ZX; {len(BAD)} rejections')


if __name__ == '__main__':
    with TemporaryDirectory(prefix='arm32-compiler-') as folder:
        suite(Path(folder))
