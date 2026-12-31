"""VFP multiple transfers, including Clang's base PCS pair return store."""
from pathlib import Path
from tempfile import TemporaryDirectory

from arm32_vfp import check

INVALID = ('vstmia r0,{d0,d2}', 'vldmia r1!,{s2,s1}', 'vldmdb r1,{d1-d2}',
           'vstmdb r2,{s0-s3}', 'vstm r1,{}', 'vldm r0,{s31-s32}',
           'vstmia r0,d0,d1', 'vldmia r0!,{d31,d32}',
           'vldm r1,{s1,s1}', 'vstmia r0,{d2-d1}', 'vstm r0,{d1}!',
           'vstmia r0,{d0[0]}', 'vldm r0,{q16}', 'vldm r0,{d1},#8')
# Clang 19 hangs on the mixed range. Check it only in the lowerer.
LOWER_ONLY = ('vldm r0,{d3-s4}', 'vstmia pc,{d0}', 'vldmia pc!,{s1}', 'vstmia r0,{d0-d16}',
                 'vldm r0!,{q0-q8}')


def cases():
    initial = (0x0123456789abcdef, 0xfedcba9876543210, 0x7ff0123487654321)
    flags = 0xa8400013
    for off in (0, 8):
        yield flags, f'mov r0,sp\nvstmia r0, {{d0, d1}}\nvldr d0,[r0,#{off}]', initial
    for suffix, write in (('ia', ''), ('ia', '!'), ('', '!'), ('db', '!')):
        for regs, size in (('d0,d1', 16), ('s1-s3', 12), ('q0', 16), ('d2', 8)):
            start = f'add r0,sp,#{size}' if suffix == 'db' else 'mov r0,sp'
            for load in (False, True):
                prefix = 'vstr d1,[sp]\nvstr d0,[sp,#8]\n' if load else ''
                op = 'vldm' if load else 'vstm'
                body = f'{prefix}{start}\n{op}{suffix} r0{write},{{{regs}}}'
                yield flags, body+'\nmov r2,sp\nsub r1,r0,r2\nvmov d0,r1,r1', initial
                if load:
                    for reg in (('d2',) if size == 8 else ('d0', 'd1')):
                        yield flags, body+f'\nvmov d0,{reg}', initial
                else:
                    for offset in range(0, size, 4):
                        yield flags, body+f'\nvldr s0,[sp,#{offset}]', initial
    for regs in ('d30-d31', 's28-s29,s30,s31', 'q15'):
        for off in (0, 8):
            yield flags, (f'vpush {{d0-d1}}\nvldmia sp!,{{{regs}}}\nvstmdb sp!,{{{regs}}}\n'
                          f'vldr d0,[sp,#{off}]\nadd sp,sp,#16'), initial
    singles = ','.join(f's{i}' for i in range(32))
    for regs in (singles, 's0-s31', 'd0-d15'):
        yield flags, (f'vstmdb sp!,{{{regs}}}\nvmov.i8 q0,#0\nvldmia sp!,{{{regs}}}'), initial


if __name__ == '__main__':
    with TemporaryDirectory(prefix='arm32-multiple-') as folder:
        check(Path(folder), cases, INVALID, LOWER_ONLY)
