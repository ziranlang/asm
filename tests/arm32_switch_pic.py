"""PIC switches in independently compiled, interworking ARM and Thumb units."""
from os import environ
from pathlib import Path
from subprocess import run
from tempfile import TemporaryDirectory

from arm32_gcc_pic import compile_unit, gcc, setup, verify


def switch(name, keys):
    cases = ''.join(f'case {k}:return (y*{i*6+3}u)^{i*37+1}u;\n' for i, k in enumerate(keys))
    return f'unsigned {name}(int x,unsigned y){{switch(x){{{cases}default:return y^231;}}}}'


DENSE = list(range(-7, 9))
HOLES = [-7, -6, -3, -2, 0, 1, 4, 5, 7, 8]
SPARSE = [-2147483648, -99, -17, -1, 0, 3, 39, 80, 2147483647]
MAIN = '''
extern int getchar(void),putchar(int);
extern unsigned first(int,unsigned),second(int,unsigned);
unsigned (*volatile callbacks[])(int,unsigned)={first,second};
int main(void){
    unsigned byte=getchar();
    int x=byte==0?(-2147483647-1):byte==255?2147483647:(int)byte-128;
    unsigned a=callbacks[0](x,byte+13),b=callbacks[1](x,byte+13);
    putchar(a&255);putchar(b&255);return (a>>8)^(b>>8);
}
'''

WIDE = list(range(-27, 28))
BAD = ('.thumb; tbb [pc,r0]; tab: .byte (dest-tab)/4; dest: bx lr',
       '.thumb; tbb [pc,r0]; tab: .short (dest-tab)/2; dest: bx lr',
       '.thumb; tbb [pc,r0]; nop; tab: .byte (dest-tab)/2; dest: bx lr',
       '.thumb; tbb [pc,r0]; tab: .byte (dest-tab)/2; .arm; dest: bx lr',
       '.thumb; tbb [pc,r0]; tab: .byte (dest-tab)/2; .file "b"; .global dest; dest: bx lr',
       '.thumb; dest: bx lr; tab: .word dest+2-tab',
       '.thumb; dest: bx lr; tab: .short dest+1-tab',
       '.arm; dest: bx lr; tab: .word dest+1-tab')


ARM_TABLE = ('.arm; ldrb r0,[r1,r0]; add pc,pc,r0,lsl #2; anchor: nop; '
             '.section .rodata; tab: .byte (dest-anchor-4)/4; .text; dest: bx lr')
BAD += tuple(ARM_TABLE.replace(old, new) for old, new in (
    ('lsl #2', 'lsl #1'), ('r0,lsl', 'r2,lsl'), ('/4', '/2'), ('-4)', '-8)'),
    ('nop', 'mov r0,r0'), ('.byte', '.short'), ('.rodata', '.data'),
    ('.text', '.section .text.other'), ('dest-', 'missing-'), ('anchor-', 'other-'),
    ('dest:', '.thumb; dest:'), ('dest:', 'nop; ' * 256 + 'dest:')))


def sections(tmp):
    flags = ['-ffunction-sections', '-fdata-sections']
    compiler = environ.get('ARM_GCC', 'arm-linux-gnueabihf-gcc')
    first = run([compiler, '-march=armv7-a', '-mfloat-abi=soft', '-marm', '-O2',
                 '-ffreestanding', '-fPIC', *flags, '-S', '-x', 'c', '-', '-o', '-'],
                input=switch('first', DENSE).encode(), check=True, stdout=-1).stdout
    assert b'.rodata.first' in first and b'-.Lrtx' in first
    second = compile_unit('thumb', switch('second', DENSE), *flags)
    return verify(tmp, [compile_unit('arm', MAIN), first, second], range(120, 138))


def matrix(tmp, mode):
    other = 'thumb' if mode == 'arm' else 'arm'
    count = 0
    for keys, opt in [(DENSE, '-O0'), (DENSE, '-O2'), (HOLES, '-Os'),
                      (SPARSE, '-O2'), (WIDE, '-O2')]:
        first = gcc(mode, switch('first', keys), opt)
        second = compile_unit(other, switch('second', keys), opt)
        if keys != SPARSE:
            if mode == 'thumb':
                marker = b'+1-.L' if opt == '-O0' else b'tbh' if keys == WIDE else b'tbb'
            else:
                marker = b'-.Lrtx'
            assert marker in first, (mode, opt, marker)
            assert b'.LJTI' in second
        main = compile_unit(mode, MAIN)
        inputs = sorted({0, 1, 254, 255, *(k+128 for k in keys if -128 < k < 127),
                         *range(120, 138), 127+min(keys), 129+max(keys)} & set(range(256)))
        count += verify(tmp, [main, first, second], inputs)
    return count


if __name__ == '__main__':
    with TemporaryDirectory(prefix='arm32-switch-') as folder:
        tmp = Path(folder)
        setup(tmp)
        run([tmp / "lower"], input=ARM_TABLE.encode(), check=True, stdout=-1)
        for text in BAD:
            bad = run([tmp / 'lower'], input=text.encode(), capture_output=True)
            assert bad.returncode == 1 and b'ARM line' in bad.stderr and not bad.stdout, text
        count = matrix(tmp, 'thumb') + matrix(tmp, 'arm') + sections(tmp)
        print(f'{count} PIC switches matched QEMU, C99 and both saved ZX paths; {len(BAD)} rejections')
