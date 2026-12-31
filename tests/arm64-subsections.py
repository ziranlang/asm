"""Numbered text and data fragments, source-order local labels and addends."""
from pathlib import Path
import runpy
import tempfile

sections = runpy.run_path(str(Path(__file__).with_name('arm64-sections.py')))
units = sections['units']
fx = units['fx']
SOURCE = b'''.file "fragments.s"
.section code,"ax",@progbits
.subsection 20
2: add x0,x0,#23
    ret
.section .rodata.values,"a",@progbits
.subsection 9
9: .byte 9
    .p2align 3,0x55
endval: .quad 98
.pushsection .rodata.values,2,"a",@progbits
    .byte 2
    .pushsection pointers,5,"a",@progbits
    .quad 9b-1, 9f+1, endval-8
    .popsection
    .byte 3
    .previous
    .quad 99
    .previous
    .byte 4
.popsection
.section code
.globl calculate
calculate:
    add x0,x0,#7
    .subsection 10
    add x0,x0,x0,lsl #1
    .p2align 4
    add x0,x0,#13
    .subsection 0
    add x0,x0,#11
.section .rodata.values
9: .byte 0,1
    .subsection 3
    .byte 5,6
.pushsection pointers,0
.p2align 3
ptrs: .quad 9b+2
.popsection
.section code
.subsection 30
.globl lookup
lookup:
    adr x1,ptrs
    ldr x2,[x1,x0,lsl #3]
    ldrb w0,[x2]
    ret
.globl readval
readval:
    adr x1,9b
    ldr x0,[x1,x0,lsl #3]
    ret
.globl branch
branch:
    cbz x0,2b
    b 2f
.subsection 25
2: sub x0,x0,#17
    ret
.pushsection offsets,7,"a",@progbits
    .word (2b-calculate)/4
.popsection
.subsection 30
.globl indirect
indirect:
    adr x3,calculate
    adr x4,deltas
    ldrsw x4,[x4]
    add x3,x3,x4,lsl #2
    br x3
.section offsets
deltas:
'''

ALIASES = b'''.file "numeric.s"
.data 13
7: .byte 13,14
.set earlier,7b+1; .set later,7f+1
.data 0
7: .byte 1,2,3
.data 2147483647
.byte 41
.p2align 4,0x77,2
.byte 42
.p2align 4,0x66
last: .byte 43
.data 4
.byte 4
.pushsection .rodata,3,"a",@progbits
.p2align 3
links: .quad earlier,later,last,last-1,7b+6,7b+7
.popsection
.text 2
    ldrb w0,[x2]
    ret
.text 0
.global pick
pick:
    adr x1,links
    ldr x2,[x1,x0,lsl #3]
'''

if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='arm64-subsections-') as folder:
        tmp = Path(folder)
        lower = fx['lower_driver'](tmp)
        probes = [f'mov x0,#{i}; bl {name}; cmp x0,#0; fmov d0,x0'
                  for name, count in [('calculate', 3), ('lookup', 4), ('readval', 3),
                                      ('branch', 2), ('indirect', 2)] for i in range(count)]
        probes += [f'mov x0,#{i}; bl pick; cmp x0,#0; fmov d0,x0' for i in range(6)]
        main, _ = fx['observations'](probes, '\n.text\n', '')
        for objects in ([SOURCE, ALIASES], [ALIASES, SOURCE]):
            units['verify'](tmp, lower, [main, *objects], probes)
        invalid = ['.subsection', '.subsection -1', '.subsection 2147483648',
                   '.subsection 1,2', '.subsection unknown', '.pushsection .data,4294967296',
                   '.text -1', '.data 99999999999999999999999']
        for body in invalid:
            sections['reject'](lower, body, 3, 'requires a subsection')
        print(f'{len(invalid)} invalid subsection directives diagnosed')
