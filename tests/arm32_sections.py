"""Compare nested ARM ELF section switches with independently linked objects."""
from os import environ
from pathlib import Path
from subprocess import run
from tempfile import TemporaryDirectory

from arm32_gcc_pic import compile_unit, setup, verify

MAIN = '''
extern int getchar(void),putchar(int);
extern unsigned visit(unsigned), generated(unsigned);
int main(void){
    unsigned i=getchar();
    unsigned v=visit(i&3);
    putchar(v);return generated(i)+v;
}
'''
GENERATED = r'''
static volatile unsigned bias=13;
unsigned generated(unsigned x){
    __asm__ volatile(".pushsection .rodata.meta,\"a\",%%progbits\n"
                     ".word 41\n.pushsection .data.meta,\"aw\",%%progbits\n"
                     ".word 99\n.popsection\n.word 43\n.popsection\n" ::: "memory");
    return bias+x*7;
}
'''


def gcc(mode, source, opt):
    compiler = environ.get('ARM_GCC', 'arm-linux-gnueabihf-gcc')
    return run([compiler, '-march=armv7-a', '-mfloat-abi=soft', '-m'+mode,
                '-masm-syntax-unified', opt, '-ffreestanding', '-fPIC',
                '-S', '-x', 'c', '-', '-o', '-'], input=source.encode(),
               check=True, stdout=-1).stdout


def interrupted(mode):
    thumb = '.thumb_func' if mode == 'thumb' else ''
    return f'''.file "nested.s"
.syntax unified
.{mode}
.section .rodata.values,"a",%progbits
.balign 4
values: .word 11
.section .text.visit,"ax",%progbits
.global visit
.type visit,%function
{thumb}
visit:
    push {{r4,lr}}
    ldr r4,.Lpool
    .balign 4
.Lanchor:
    .pushsection .data.extra,"aw",%progbits
    .word 67
    .pushsection helpers,"ax",%progbits
    .balign 4
    .type helper,%function
    {thumb}
helper:
    add r0,r0,#7
    .previous
    .word 71
    .previous
    bx lr
    .popsection
    .word 73
    .popsection
    .previous
    .word 23
    .pushsection .rodata.values
    .word 31
    .popsection
    .word 47
    .previous
    {'add r4,pc' if mode == 'thumb' else 'add r4,pc,r4'}
    ldr r0,[r4,r0,lsl #2]
    bl helper
    .pushsection helpers
    mov r0,#255
    bx lr
    .popsection
    ldr r1,.Lpool2
    ldr r1,[r1,#4]
    add r0,r0,r1
    pop {{r4,pc}}
    .balign 4
.Lpool: .word values-(.Lanchor+{4 if mode == 'thumb' else 8})
    .pushsection .data.extra
    .word 81
    .popsection
.Lpool2: .word .Ltable
.Ltable: .word 33
    .pushsection .data.extra
    .word 123
    .popsection
    .word 17
    .ltorg
'''.encode()


BAD = ('.popsection', '.previous', '.pushsection', '.pushsection .data',
       '.pushsection .data; .popsection 1', '.data; .previous 1',
       '.pushsection .data,-2; .popsection', '.pushsection .data,aw; .popsection',
       '.pushsection .data; .file "next.s"; .popsection',
       '.data; .file "next.s"; .previous', '.section',
       '.section custom,"ax",%progbits; .section custom,"aw",%progbits',
       '.pushsection .tbss; .word 1; .popsection',
       '.pushsection .tdata; .pushsection .data; .popsection; bx lr; .popsection')


if __name__ == '__main__':
    with TemporaryDirectory(prefix='arm32-sections-') as folder:
        tmp = Path(folder)
        setup(tmp)
        for text in BAD:
            bad = run([tmp / 'lower'], input=('main: bx lr; '+text).encode(), capture_output=True)
            assert bad.returncode == 1 and b'ARM line' in bad.stderr and not bad.stdout, text
        count = 0
        for mode, other in [('arm', 'thumb'), ('thumb', 'arm')]:
            for compiler in (gcc, compile_unit):
                generated = compiler(mode, GENERATED, '-O2')
                assert b'.rodata.meta' in generated and b'.data.meta' in generated
                units = [compile_unit(other, MAIN), interrupted(mode), generated]
                count += verify(tmp, units, [0, 1, 2, 3, 127, 128, 254, 255])
            deep = ''.join(f'.pushsection other{i},"a",%progbits\n.word {i}\n' for i in range(20))
            deep += '.popsection\n' * 20
            nested = interrupted(mode).replace(b'.word 23', b'.word 23\n' + deep.encode())
            count += verify(tmp, [compile_unit(other, MAIN), nested, generated], range(4))
        print(f'{count} nested section cases matched QEMU, C99 and both saved ZX paths; {len(BAD)} rejections')
