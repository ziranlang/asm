"""Interoperate between ARM ELF GOT_BREL, GOTOFF32 and Clang GOT_PREL."""
from pathlib import Path
from subprocess import run
from tempfile import TemporaryDirectory

from arm32_units import CLANG, HERE, START, compile_unit, verify

MAIN = '''
extern int getchar(void);
extern unsigned data[], *cursor, (*handler)(unsigned), step(unsigned), visit(unsigned);
int main(void){
    unsigned x=getchar();
    if(cursor!=data+1 || handler!=step)return 201;
    *cursor+=x;
    unsigned a=visit(x);
    cursor=data+2;
    unsigned b=visit(x+1);
    return a*3+b*7+data[1]+data[2];
}
'''
PROVIDER = '''
unsigned data[]={5,11,17,23};
unsigned *cursor=data+1;
unsigned step(unsigned x){return x*13+*cursor;}
unsigned (*handler)(unsigned)=step;
'''


def visitor(mode):
    thumb = mode == 'thumb'
    return f'''.file "visit.s"
.syntax unified
.text
.{mode}
.global visit
.type visit,%function
{'.thumb_func' if thumb else ''}
visit:
    push {{r4,r5,r6,lr}}
    ldr r4,.Lpool
.LPIC0:
    add r4,pc,r4
    ldr r3,.Lpool+4
    ldr r5,[r4,r3]
    ldr r5,[r5]
    ldr r2,.Lpool+8
    ldr r3,[r4,r2]
    ldr r3,[r3]
    blx r3
    ldr r2,.Lpool+12
    ldr r3,[r4,r2]
    ldr r1,.Lpool+16
    add r1,r4,r1
    cmp r3,r1
    bne .Lbad
    ldr r2,.Lpool+20
    ldr r6,[r4,r2]
    add r0,r0,r6
    str r0,[r5]
    pop {{r4,r5,r6,pc}}
.Lbad:
    mov r0,#231
    pop {{r4,r5,r6,pc}}
.align 2
.Lpool:
    .word _GLOBAL_OFFSET_TABLE_-(.LPIC0+{4 if thumb else 8})
    .word cursor(GOT)
    .word handler(GOT)
    .word step(GOT)
    .word step(GOTOFF)
    .word local(GOTOFF)
.data
.align 2
local: .word 31
'''.encode()


BAD = ('missing(GOT)', 'missing(GOTOFF)', 'data(GOT)+4', 'data(GOT', 'data(GOTX)',
       'data(GOT_PREL)', 'data+1(GOT)', '1(GOT)', '_GLOBAL_OFFSET_TABLE_-(main+4)',
       '_GLOBAL_OFFSET_TABLE_-(missing+8)', '_GLOBAL_OFFSET_TABLE_-(main+8)+4')


INVALID = ('.text; .set x,. + 0', '.data; .set x,. + 65536', '.data; .set x,. + -1',
           '.data; .set x,. + missing', '.data; .set x,. + 1 + 2',
           '.data; .file "new.s"; .set x,. + 4', '.data; .tdata; .set x,. + 0',
           '.data; x: .word 1; .word x(GOT); .space 32504',
           '.tdata; x: .word 1; .text; .word x(GOT)', '.data; x: .word 1; ldr r0,x+65536')


def setup(tmp):
    run(CLANG + ['-x', 'assembler', '-c', '-', '-o', tmp / 'start.o'], input=START, check=True)
    run(['cc', '-std=c99', '-Wall', '-Wextra', '-Werror', HERE / 'arm32.c',
         '-o', tmp / 'lower'], check=True)


def suite(tmp):
    setup(tmp)
    for expr in BAD:
        text = f'.arm; main: bx lr; data: .word 1; .word {expr}'.encode()
        result = run([tmp / 'lower'], input=text, capture_output=True)
        assert result.returncode == 1 and b'ARM line' in result.stderr and not result.stdout, expr
    for statement in INVALID:
        text = f'main: bx lr; {statement}'.encode()
        result = run([tmp / 'lower'], input=text, capture_output=True)
        assert result.returncode == 1 and b'ARM line' in result.stderr and not result.stdout, statement
    count = 0
    for mode, other in [('arm', 'thumb'), ('thumb', 'arm')]:
        main = compile_unit(other, MAIN)
        assert b'(GOT_PREL)' in main
        for target in (mode, other):
            provider = compile_unit(target, PROVIDER)
            for units in ([main, visitor(mode), provider], [provider, visitor(mode), main]):
                count += verify(tmp, units, [0, 1, 31, 128, 255])
    print(f'{count} mixed GOT cases matched QEMU, C99 and both saved ZX paths; {len(BAD)+len(INVALID)} rejections')


if __name__ == '__main__':
    with TemporaryDirectory(prefix='arm32-got-') as folder:
        suite(Path(folder))
