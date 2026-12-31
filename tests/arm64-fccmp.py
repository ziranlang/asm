"""Check conditional floating compares, including real Clang-generated guards."""
from pathlib import Path
import runpy
import tempfile

fx = runpy.run_path(str(Path(__file__).with_name('arm64-fp-extra.py')))
SOURCE = b'''
int guard32(float a, float b, int enabled) {return enabled && a < b ? 18 : 22;}
int guard64(double a, double b, int enabled) {return enabled && a < b ? 18 : 22;}
int chain(float a, float b, float c, float d) {return a == b && c != d;}
'''


def workload():
    asm = fx['checked'](*fx['CLANG'], '-ffreestanding', '-O2', '-S', '-x', 'c', '-',
                        '-o', '-', data=SOURCE).decode()
    for token in ('fccmp\ts', 'fccmp\td'):
        if token not in asm:
            raise RuntimeError(f'Clang did not generate {token}')
    probes, expected = [], []
    for reg, width in [('s', 32), ('d', 64)]:
        for enabled in (0, 1):
            for a in ('-1.0', '1.0', '2.0'):
                probes.append(f'mov w0,#{enabled}; fmov {reg}0,#{a}; fmov {reg}1,#1.0; '
                              f'bl guard{width}; fmov s0,w0')
    for a in ('1.0', '2.0'):
        for c in ('1.0', '2.0'):
            probes.append(f'fmov s0,#{a}; fmov s1,#1.0; fmov s2,#{c}; fmov s3,#1.0; '
                          'bl chain; fmov s0,w0')

    def case(code, nzcv, extra=0):
        # Keep IXC set so both predicated paths must preserve prior exceptions.
        probes.append('mov x6,#16; msr fpsr,x6; ' + code + '; mrs x6,fpsr; fmov d0,x6')
        expected.append((len(probes)-1, nzcv, 16 | extra))

    for imm in range(16):
        case(f'cmp wzr,wzr; fccmp d0,d1,#{imm},ne', imm)
    for cc in 'eq ne cs hs cc lo mi pl vs vc hi ls ge lt gt le al nv'.split():
        for mask in (0, 15, 6, 9):
            probes.append(f'mov x5,#{mask << 28}; msr nzcv,x5; fmov s1,#-1.0; '
                          f'fmov s2,#1.0; fccmp s1,s2,#7,{cc}; mrs x6,nzcv; fmov d0,x6')
    for reg, integer, quiet, signal in [('h', 'w', 0x7e00, 0x7d00),
                                        ('s', 'w', 0x7fc00000, 0x7f800001),
                                        ('d', 'x', 0x7ff8000000000000, 0x7ff0000000000001)]:
        for op in ('fccmp', 'fccmpe'):
            for nan in (quiet, signal):
                # A single MOV cannot encode every signalling payload.
                init = f'mov {integer}5,#{nan & ~1}; '
                if nan & 1:
                    init += f'add {integer}5,{integer}5,#1; '
                init += f'fmov {reg}1,{integer}5; fmov {reg}2,#1.0; cmp wzr,wzr; '
                case(init + f'{op} {reg}1,{reg}2,#5,ne', 5)
                case(init + f'{op} {reg}2,{reg}1,#5,eq', 3, int(op == 'fccmpe' or nan == signal))
            init = (f'mov x6,#{1 << (19 if reg == "h" else 24)}; msr fpcr,x6; '
                    f'mov {integer}5,#1; fmov {reg}1,{integer}5; fmov {reg}2,#0.0; cmp wzr,wzr; ')
            case(init + f'{op} {reg}1,{reg}2,#11,ne', 11)
            case(init + f'{op} {reg}1,{reg}2,#11,eq', 6, 0 if reg == 'h' else 128)
    source, probes = fx['observations'](probes, '\n.text\n', asm)
    return source.replace(b'.arch armv8-a\n', b'.arch armv8.2-a+fp16\n', 1), probes, expected


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='arm64-fccmp-') as folder:
        tmp = Path(folder)
        lower = fx['lower_driver'](tmp)
        fx['CLANG'].append('-march=armv8.2-a+fp16')
        fx['reject_forms'](lower, ['fccmp h0,s1,#0,eq', 'fccmpe s0,d1,#1,ne',
                                   'fccmp v0.4s,v1.4s,#1,eq', 'fccmp d1,#0.0,#3,lt',
                                   'fccmp s0,s1,#16,eq', 'fccmpe s0,s1,#-1,ne',
                                   'fccmp d0,d1,#0,bad', 'fccmp s1,s2', 'fccmpe b0,b1,#1,gt'], '')
        source, probes, expected = workload()
        fx['verify'](tmp, True, lower, source, probes)
        raw = fx['checked']('qemu-aarch64', tmp / 'native')
        for i, nzcv, status in expected:
            offset = i * 18
            if raw[offset+8] != nzcv or int.from_bytes(raw[offset:offset+8], 'little') != status:
                raise RuntimeError(f'{probes[i]} expected NZCV {nzcv}, FPSR {status}')
        print(f'{len(expected)} independent NZCV and sticky exception checks passed')
