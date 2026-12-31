"""Bounded GNU alignment and GCC data anchors in linked AArch64 units."""
from pathlib import Path
import runpy
import tempfile

units = runpy.run_path(str(Path(__file__).with_name('arm64-units.py')))
fx = units['fx']
LAYOUT = b'''.file "layout.s"
.text
.p2align 5
.global measure
measure:
    mov x10,x30
    .p2align 5,,15
skipped:
    adr x0,skipped
    adr x1,measure
    sub x0,x0,x1
    bl increment
    .p2align 5,,15
aligned:
    adr x1,aligned
    adr x2,measure
    sub x1,x1,x2
    add x0,x0,x1,lsl #8
    ret x10
increment:
    add x0,x0,#1
    ret
.section .rodata
.p2align 4
.global bytes,mid,endptr
bytes: .byte 1
    .balign 16,,7
    .byte 2
    .set .LANCHOR0,. + 5
    .p2align 3,0xa7,6
    .byte 3
    .set mid,. - 1
    .balign 16,0x4d,7
endptr: .xword .LANCHOR0
'''
CLIENT = b'''
extern const unsigned char bytes[],mid,*endptr;
unsigned long inspect(long i) {
    return bytes[i]+(unsigned long)mid*256+(unsigned long)*endptr*65536;
}
'''


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='arm64-align-') as folder:
        tmp = Path(folder)
        lower = fx['lower_driver'](tmp)
        probes = ['bl measure; fmov d0,x0'] + [
            f'mov x0,#{i}; bl inspect; fmov d0,x0' for i in range(16)]
        main, _ = fx['observations'](probes, '\n.text\n', '')
        units['verify'](tmp, lower, [main, units['compile_unit'](CLIENT), LAYOUT], probes)
        for body in ('.p2align 2,,', '.p2align 4,,,8', '.p2align 4,0,3,2', '.balign 3,,2',
                     '.p2align 2,,bad', '.data\n.p2align 3,256,7', '.set bad,.+8',
                     '.data\n.set bad,.-65535', '.data\n.set bad,.+65535', 'add x0,,x1'):
            units['reloc']['reject'](lower, body)
