"""Numbered ELF fragments in ARM and Thumb code, literals and packed data."""
from pathlib import Path
from subprocess import run
from tempfile import TemporaryDirectory

from arm32_got import compile_unit, setup, verify

MAIN = '''
extern int getchar(void),putchar(int);
extern unsigned visit(unsigned),pick(unsigned);
int main(void){
    unsigned x=getchar();
    putchar(visit(x));return pick(x&7);
}
'''


def fragments(mode):
    other = 'arm' if mode == 'thumb' else 'thumb'
    thumb = '.thumb_func' if mode == 'thumb' else ''
    return f'''.file "fragments.s"
.syntax unified
.{mode}
.text 20
2:  add r0,r0,#23
    bx lr
.text 0
.global visit
.type visit,%function
{thumb}
visit:
    push {{r4,lr}}
    blx helper
    .pushsection .text,60,"ax",%progbits
    .{other}
    .balign 4
    .type helper,%function
    {'.thumb_func' if other == 'thumb' else ''}
helper:
    add r0,r0,#7
    bx lr
    .popsection
    .{mode}
    pop {{r4,lr}}
    .subsection 10
    add r0,r0,r0,lsl #1
    .previous
    add r0,r0,#11
    .previous
    ldr r1,8f
    add r0,r0,r1
    tst r0,#1
    beq 2b
    b 2f
.text 5
    add r0,r0,#31
.text 15
2:  sub r0,r0,#17
    bx lr
.text 40
.balign 4
8:  .word 57
    .word 87
    .pool
.text 30
.global pick
.type pick,%function
{thumb}
pick:
    ldr r1,8b+4
    ldr r2,8f
    ldr r2,[r2,r0,lsl #2]
    ldrb r0,[r2]
    add r0,r0,r1
    bx lr
.text 50
.balign 4
8:  .word links
.data 13
7:  .byte 13,14
.set earlier,7b+1
.set later,7f+1
.data 0
7:  .byte 1,2,3
.data 2147483647
    .p2align 4,,2
    .byte 41
    .p2align 4,0x77,2
    .byte 42
    .p2align 4,0x66
last: .byte 43
.pushsection .data,4,"aw",%progbits
    .byte 4
    .pushsection .rodata.ptrs,9,"a",%progbits
    .word last-1,7b+6,7b+7,7b+3
    .popsection
    .previous
    .byte 44
    .previous
.popsection
.section .rodata.ptrs
.balign 4
links: .word earlier,later,last,last+1
'''.encode()


BAD = ('.subsection', '.subsection -1', '.subsection 2147483648',
       '.subsection 1,2', '.subsection unknown', '.pushsection .data,4294967296; .popsection',
       '.text -1', '.data 99999999999999999999999', '.text 1,2', '.subsection #1',
       '.subsection 3; b 1f', '.text 2; ldr r0,3b', '.data 1; .word 9f')


if __name__ == '__main__':
    with TemporaryDirectory(prefix='arm32-subsections-') as folder:
        tmp = Path(folder)
        setup(tmp)
        for text in BAD:
            result = run([tmp / 'lower'], input=('main: bx lr; '+text).encode(), capture_output=True)
            assert result.returncode == 1 and b'ARM line' in result.stderr and not result.stdout, text
        count = 0
        for mode, other in [('arm', 'thumb'), ('thumb', 'arm')]:
            units = [compile_unit(other, MAIN), fragments(mode)]
            for order in (units, units[::-1]):
                count += verify(tmp, order, [*range(8), 127, 128, 254, 255])
        print(f'{count} numbered subsection cases matched QEMU, C99 and both saved ZX paths; {len(BAD)} rejections')
