"""Hard-float Clang literal pools and overlapping S/D loads in ARM and Thumb."""
from pathlib import Path
from subprocess import run
from tempfile import TemporaryDirectory

from arm32_neon import CLANG
from arm32_vfp import check

SOURCE = b'''
double scale(double x) { return x * 3.141592653589793; }
float offset(float x) { return x + 0.1f; }
'''
INVALID = ('vldr q0,main', 'vldr d32,main', 'vldr s32,main',
           'vldr d0,main,#4', 'vldr d0,[main]')
UNRESOLVED = ('vldr d1,.Lmissing', 'vldr s0,=main', 'vldr d0,main+2')


def functions(mode):
    code = run([*CLANG, '-m'+mode, '-mfloat-abi=hard', '-mfpu=neon-vfpv4',
                '-O2', '-S', '-x', 'c', '-', '-o', '-'], input=SOURCE,
               stdout=-1, check=True).stdout
    assert b'vldr\td' in code and b'vldr\ts' in code and b'.LCPI' in code
    return code + b'\n.text\n.balign 8\n.Lpool:\n.long 0x89abcdef,0x7ff01234\n'


def cases():
    for op in ('bl scale', 'bl offset', 'vldr d1,.Lpool\nvmov d0,d1',
               'vldr s1,.Lpool', 'vldr s0,.Lpool+4', 'vldr d31,.Lpool\nvmov d0,d31',
               'vldr d0,.Lforward\nb .Lafter\n.balign 8\n.Lforward:\n'
               '.long 0x12345678,0x80000000\n.Lafter:'):
        yield 0xa8400013, op, (0x3ff000003f800000, 0, 0)


if __name__ == '__main__':
    with TemporaryDirectory(prefix='arm32-literal-') as folder:
        check(Path(folder), cases, INVALID, UNRESOLVED, functions)
