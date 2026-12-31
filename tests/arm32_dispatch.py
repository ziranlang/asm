"""Compiler-selected indirect transfers across independently linked ARM units."""
from pathlib import Path
from subprocess import run
from tempfile import TemporaryDirectory

from arm32_units import CLANG, HERE, START, compile_unit, verify


DISPATCH = '''
unsigned choose(unsigned x) {
    static const TYPE offsets[]={&&A-&&BASE,&&B-&&BASE,&&C-&&BASE,&&D-&&BASE};
    goto *(&&BASE+offsets[x&3]);
A:  return x+7;
B:  return x*3;
C:  return x-1;
D:  return x^57;
}
'''
CALLER = '''
extern int getchar(void);
extern unsigned choose(unsigned);
unsigned (*volatile fp)(unsigned)=choose;
int main(void){unsigned x=getchar();return fp(x)+fp(x+1)*7;}
'''


def switches(tmp):
    count = 0
    for mode, other in [('arm', 'thumb'), ('thumb', 'arm')]:
        caller = compile_unit(other, CALLER)
        assert b'blx\t' in caller
        for kind, directive in [('signed char', b'.byte'), ('short', b'.short'), ('int', b'.long')]:
            for base in ('B', 'C'):
                unit = compile_unit(mode, DISPATCH.replace('TYPE', kind).replace('BASE', base))
                assert directive + b'\t.Ltmp' in unit and b'-.Ltmp' in unit
                count += verify(tmp, [caller, unit], [0, 1, 2, 3, 127, 255])
    return count


BAD = ('a: bx lr; .byte a-missing', 'a: bx lr; x: .short a-x',
       '.arm; a: bx lr; .thumb; b: bx lr; .long a-b',
       'a: bx lr; ' + 'nop; '*32 + 'b: bx lr; .byte a-b',
       'a: bx lr; b: bx lr; .short a-b+1')


if __name__ == '__main__':
    with TemporaryDirectory(prefix='arm32-dispatch-') as folder:
        tmp = Path(folder)
        run(CLANG + ['-x', 'assembler', '-c', '-', '-o', tmp / 'start.o'], input=START, check=True)
        run(['cc', '-std=c99', '-Wall', '-Wextra', '-Werror', HERE / 'arm32.c',
             '-o', tmp / 'lower'], check=True)
        for text in BAD:
            result = run([tmp / 'lower'], input=text.encode(), capture_output=True)
            assert result.returncode == 1 and b'ARM line' in result.stderr and not result.stdout, text
        count = switches(tmp)
        print(f'{count} linked QEMU cases matched C99 and both saved ZX paths; {len(BAD)} rejections')
