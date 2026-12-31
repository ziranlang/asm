"""Exercise AArch64 fixed-point conversions and widening half FMA with QEMU."""
from pathlib import Path
import runpy
import tempfile

fx = runpy.run_path(str(Path(__file__).with_name('arm64-fp-extra.py')))
ARCH = 'armv8.2-a+fp16+fp16fml'
DATA = '''
.section .rodata
.p2align 4
half: .hword 1,0x7d11,0xfe23,0x4000,0x3c01,0x8400,0x7c00,0x7bff
more: .hword 0x3c00,0x4000,0x4200,0x4400,0x3c01,0x3800,0,0xbc00
acc: .word 0xbf804000,0x80000001,0x7fc00042,0x3f800000
words: .word 0x3effffff,0xbf000001,0x7f800000,0x7f800011
longs: .xword 0x3fefffffffffffff,0xbfe0000000000001
ints: .xword 0x8000000000000001,0xffffffffffffffff
.text
'''


def workload():
    probes = []

    def case(code, mode=0):
        probes.extend([f'mov x5,#{mode}; msr fpcr,x5; msr fpsr,xzr; ' + code,
                       'mrs x5,fpsr; fmov d0,x5'])

    for shape, bits, source in [('4h', 16, 'half'), ('8h', 16, 'half'),
                                ('2s', 32, 'words'), ('4s', 32, 'words'), ('2d', 64, 'longs')]:
        for scale in (1, bits):
            for op in ('scvtf', 'ucvtf', 'fcvtzs', 'fcvtzu'):
                label = 'ints' if op[0] != 'f' else source
                case(f'ldr q0,{label}; {op} v0.{shape},v0.{shape},#{scale}')
    for mode in (0, 1 << 22, 2 << 22, 3 << 22, 1 << 19):
        for op, value, scale in [('ucvtf', 1, 24), ('scvtf', -1, 25), ('ucvtf', 1, 64),
                                 ('ucvtf', -1, 64), ('scvtf', -1, 64), ('ucvtf', -1, 1),
                                 ('scvtf', 4099, 3), ('ucvtf', 65520, 1)]:
            case(f'mov x1,#{value}; {op} h0,x1,#{scale}', mode)
        case('mov w1,#-1; ucvtf s0,w1,#32', mode)
        case('mov x1,#-1; ucvtf d0,x1,#64', mode)
        case('ldr q1,half; fcvtzs x1,h1,#64; fmov d0,x1', mode)
        case('ldr q1,words; fcvtzu w1,s1,#32; fmov s0,w1', mode)
        case('ldr q1,longs; fcvtzs x1,d1,#64; fmov d0,x1', mode)
        case('ldr q1,ints; scvtf v0.8h,v1.8h,#16', mode)
        case('ldr q1,half; fcvtzu v0.8h,v1.8h,#16', mode)
    for bits in ('h', 's', 'd'):
        case(f'fmov {bits}1,#-1.5; fcvtzs {bits}0,{bits}1,#3')
        case(f'mov x1,#-1; fmov {bits}1,{"w" if bits == "s" else "x"}1; scvtf {bits}0,{bits}1,#4')
    prefix = 'ldr q0,acc; ldr q1,half; ldr q2,more; '
    for count in (2, 4):
        for op in ('fmlal', 'fmlal2', 'fmlsl', 'fmlsl2'):
            base = f'{op} v0.{count}s,v1.{count}h,'
            case(prefix + base + f'v2.{count}h')
            case(prefix + base + 'v2.h[7]')
            case(prefix + base + 'v0.h[1]')
            case(prefix + f'{op} v0.{count}s,v0.{count}h,v2.{count}h')
    for mode in (1 << 19, 1 << 24, 1 << 25, 1 << 22, 2 << 22, 3 << 22):
        for op in ('fmlal', 'fmlal2', 'fmlsl', 'fmlsl2'):
            case(prefix + f'{op} v0.4s,v1.4h,v2.4h', mode)
    case(prefix + 'fmlal v0.4s,v1.4h,v2.4h; fcvtzs v0.4s,v0.4s,#31')
    source, probes = fx['observations'](probes, DATA, '')
    return source.replace(b'.arch armv8-a\n', f'.arch {ARCH}\n'.encode(), 1), probes


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='arm64-scaled-') as folder:
        tmp = Path(folder)
        lower = fx['lower_driver'](tmp)
        fx['CLANG'].append('-march=' + ARCH)
        fx['reject_forms'](lower, ['scvtf h0,h1,#0', 'ucvtf v0.4s,v1.4s,#33', 'fcvtzu x0,h1,#65',
                                   'fcvtzs v0.4h,v1.4h,#17', 'fcvtns w0,s1,#2',
                                   'fcvtzs v0.4s,v1.2s,#2', 'scvtf h0,h1,#17',
                                   'fmlal v0.4s,v1.8h,v2.8h', 'fmlal2 v0.2s,v1.4h,v2.4h',
                                   'fmlsl v0.4s,v1.4h,v16.h[0]', 'fmlsl2 v0.2s,v1.2h,v1.h[8]',
                                   'fmlal v0.4s,v1.4h,v1.s[1]', 'fmlal s0,h1,h2'], '')
        # Clang 19 accepts out-of-range W-register scales and wraps the
        # encoded immediate. Reject these before they can change the value.
        for op in ('scvtf s0,w1,#0', 'ucvtf d0,w1,#33', 'scvtf s0,w1,#-1'):
            result = fx['run'](lower, input=f'.text\nmain:\n{op}\nret\n'.encode())
            if result.returncode != 1 or b'AArch64 line 3:' not in result.stderr:
                raise RuntimeError(f'invalid scale accepted: {op}')
        fx['verify'](tmp, True, lower, *workload())
