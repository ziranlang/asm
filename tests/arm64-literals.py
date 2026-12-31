"""AArch64 LDR pseudo-literals, local symbol offsets and PC-relative loads."""
from pathlib import Path
import runpy
import tempfile

fx = runpy.run_path(str(Path(__file__).with_name('arm64-fp-extra.py')))
DATA = '''
.ltorg
.text
callee:
    add x0,x0,#7
    ret
.pool
.section .rodata
.p2align 3
array: .word 0x80000001,0x7fffffff,0x12345678,0xfedcba98
end_array:
.text
'''


def workload():
    probes = []
    for r, values in [('w', ['0', '-1', '0xffffffff', '-2147483648', 'SMALL', '(SMALL*3-2)']),
                      ('x', ['0x8000000000000000', '0xfedcba9876543210', '-1', 'LARGE'])]:
        for value in values:
            probes.append(f'mov x5,#-1; ldr {r}5,={value}; fmov d0,x5')
    for expr in ('array', 'array+4', 'array+8', 'end_array-4'):
        probes.append(f'ldr w3,{expr}; ldrsw x4,{expr}; fmov d0,x3; ins v0.d[1],x4')
        probes.append(f'ldr x3,={expr}; ldrsw x4,[x3]; fmov d0,x4')
    for expr in ('array', 'array+8', 'end_array-8'):
        probes.append(f'ldr x3,{expr}; ldr w4,={expr}; ldr x5,[x4]; fmov d0,x3; ins v0.d[1],x5')
    probes.append('mov x0,#45; ldr x4,=callee; blr x4; fmov d0,x0')
    source, probes = fx['observations'](probes, DATA, '')
    return b'.equ SMALL,71\n.equ LARGE,0x123456789abcdef0\n' + source, probes


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='arm64-literals-') as folder:
        tmp = Path(folder)
        lower = fx['lower_driver'](tmp)
        fx['reject_forms'](lower, [
            'ldr w1,=0x100000000', 'ldr w1,=-2147483649', 'ldrsw x0,=main', 'ldrb w0,=main',
            'ldr sp,=main', 'ldur x1,main', 'ldrsw w0,main', 'str x1,main'], '')
        fx['verify'](tmp, True, lower, *workload())
