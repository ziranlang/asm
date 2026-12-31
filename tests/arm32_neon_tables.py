"""Compare typed NEON byte lookups and extensions with Clang and QEMU."""
from pathlib import Path
from tempfile import TemporaryDirectory

from arm32_units import compile_unit
from arm32_vfp import check

SOURCE = '''
#include <arm_neon.h>
uint8x8_t lookup4(uint8x8x4_t table, uint8x8_t index) {
    return vtbl4_u8(table, index);
}
uint8x8_t extend4(uint8x8_t old, uint8x8x4_t table, uint8x8_t index) {
    return vtbx4_u8(old, table, index);
}
'''
INVALID = ('vtbl.u8 q0,{q1},d0', 'vtbx.8 d0,{q1},s0', 'vtbl.16 d0,{q1},d0',
           'vtbx.u8 d0,{q0,q2},d1', 'vtbl.8 d0,{q0-q2},d1', 'vtbx.8 d0,{q16},d1',
           'vtbl.u8 d0,{d0,q1},d1', 'vtbx.u8 d0,{q0,d1},d2', 'vtbl.8 d0,{q1[1]},d2',
           'vtbx.8 d0,d1,d2,d3', 'vtbl.8 d0,{},d2', 'vtbx.u8 d0,{q1},d2!')


def functions(mode):
    code = compile_unit(mode, SOURCE, '-mfpu=neon', '-mfloat-abi=hard')
    assert b'vtbl.8' in code and b'vtbx.8' in code
    return code


def cases():
    flags = 0xa8c00013
    for indices in ((0, 7, 8, 15, 16, 23, 24, 31), (32, 33, 127, 255, 30, 22, 14, 6)):
        values = (0x1716151413121110, 0x2726252423222120, int.from_bytes(indices, 'little'))
        init = 'vmov d5,d2\nvmov.i8 d2,#0x35\nvmov.i8 d3,#0x47\nvmov.i8 d4,#0x59\n'
        yield flags, init+'vmov d4,d5\nbl lookup4', values
        yield flags, init+'bl extend4', values
        for op in ('vtbl', 'vtbx'):
            for suffix in ('8', 'u8', 'i8', 's8', 'p8'):
                for table in ('{q0}', '{q0,q1}', '{q0-q1}', '{q0,d2}', '{d1,q1}',
                              '{d0-d1,d2-d3}', 'q0', 'd1'):
                    yield flags, init+f'{op}.{suffix} d0,{table},d5', values
            yield flags, init+f'vmov d30,d5\n{op}.u8 d0,{{q0}},q15', values
            yield flags, init+f'{op}.u8 d5,{{q0,q1}},d5\nvmov d0,d5', values
            yield flags, init+f'{op}.8 d0,{{q1,q2}},d5', values
            yield flags, init+f'vmov q15,q0\n{op}.u8 d31,{{q15}},d5\nvmov d0,d31', values


if __name__ == '__main__':
    with TemporaryDirectory(prefix='arm32-tables-') as folder:
        check(Path(folder), cases, INVALID, functions=functions)
