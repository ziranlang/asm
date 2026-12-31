"""Nested ELF section switches, interrupted data and instruction streams."""
from pathlib import Path
import runpy
import tempfile

from portable import run

units = runpy.run_path(str(Path(__file__).with_name('arm64-units.py')))
fx = units['fx']
SOURCE = b'''.file "sections.s"
.section .rodata.outer,"a",@progbits
.p2align 3
values: .quad 11
.text
.globl run
run:
    adr x3,values
    .pushsection .rodata.offsets,"a",@progbits
    .p2align 2
offsets: .word left-base
    .pushsection nested,"ax",@progbits
    .p2align 4
helper:
    add x0,x0,#19
    .previous
    .word right-base
    .previous
    ret
    .popsection
    .word middle-base
    .previous
    ldr x4,[x3,x0,lsl #3]
    .previous
    .word last-base
    .popsection
    .previous
    .quad 23
    .pushsection .data,"aw",@progbits
bias: .quad 99
    .popsection
    .quad 31,47
    .previous
    adr x5,offsets
    ldrsw x6,[x5,x0,lsl #2]
    adr x7,base
    add x7,x7,x6
    mov x0,x4
    br x7
left: b helper
base:
right: add x0,x0,#5
    ret
middle: adr x8,bias
    ldr x8,[x8]
    add x0,x0,x8
    ret
last: neg x0,x0
    ret
'''


def reject(lower, body, line, reason):
    result = run(lower, input=('.text\nmain: ret\n'+body+'\n').encode())
    if (result.returncode != 1 or result.stdout or f'AArch64 line {line}:'.encode() not in result.stderr
            or reason.encode() not in result.stderr):
        raise RuntimeError(f'{body!r}: {result.stderr!r}')


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='arm64-sections-') as folder:
        tmp = Path(folder)
        lower = fx['lower_driver'](tmp)
        probes = [f'mov x0,#{i}; bl run; cmp x0,#0; fmov d0,x0' for i in range(4)]
        main, _ = fx['observations'](probes, '\n.text\n', '')
        units['verify'](tmp, lower, [main, SOURCE], probes)
        # Cross allocation boundaries in the section and frame arrays. The
        # same section can be pushed again without rolling back its cursor.
        deep = b'.file "deep.s"\n.text\n.globl deep\ndeep:\n    adr x1,table\n'
        deep += b'.pushsection .rodata,0,"a",@progbits\n.p2align 3\ntable: .quad 1\n'
        for i in range(20):
            deep += f'.pushsection const{i},"a",@progbits\n.quad {100+i}\n'.encode()
        deep += b'.pushsection .rodata\n.quad 2\n.popsection\n'
        deep += b'.popsection\n' * 20
        deep += b'.quad 3\n.popsection\nldr x0,[x1,x0,lsl #3]\nret\n'
        probes = [f'mov x0,#{i}; bl deep; cmp x0,#0; fmov d0,x0' for i in range(3)]
        main, _ = fx['observations'](probes, '\n.text\n', '')
        units['verify'](tmp, lower, [main, deep], probes)
        invalid = [
            ('.popsection', 3, 'without .pushsection'),
            ('.pushsection', 3, 'requires a section name'),
            ('.pushsection .data\n.pushsection .text\nret', 4, 'without matching'),
            ('.pushsection .data\n.file "b"\n.popsection', 3, 'without matching'),
            ('.pushsection .data\n.popsection 1', 4, 'takes no operands'),
            ('.previous .text', 3, 'takes no operands'),
            ('.file "next"\n.previous', 4, 'without prior section'),
            ('.pushsection .data,notflags', 3, 'quoted flags'),
            ('.pushsection .data,-3', 3, 'requires a subsection'),
            ('.pushsection .data,"aw"\n.pushsection .data,"ax"', 4, '.pushsection'),
        ]
        for case in invalid:
            reject(lower, *case)
        print(f'{len(invalid)} malformed or unsupported forms diagnosed at the expected lines')
