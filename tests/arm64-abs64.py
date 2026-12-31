"""Clang PIC integer initializers with full-width ELF ABS64 addends."""
from pathlib import Path
import runpy
import tempfile

units = runpy.run_path(str(Path(__file__).with_name('arm64-units.py')))
fx = units['fx']
compile_unit = units['compile_unit']
HEADER = b'''
typedef unsigned long U;
typedef long (*Op)(long);
extern long alias(long), values[], optional __attribute__((weak));
'''
TABLE = b'''
U links[] = {(U)alias + 0x5a00000000000000UL,
             (U)(values+2) + 0xab00000000000000UL,
             (U)&optional-8, (U)values-0x100000000UL,
             (U)alias-65535, (U)values+0x8000000000000000UL};
'''
CLIENT = b'''
extern U links[];
long call(long k) {
    Op f=(Op)(links[0]&0x00ffffffffffffffUL);
    long *p=(long *)(links[1]&0x00ffffffffffffffUL);
    long *q=(long *)(links[3]+0x100000000UL);
    return f(p[k]+q[k])+((links[0]>>56)^(links[1]>>56));
}
U inspect(long k) {
    U opt=links[2]+8;
    long *p=(long *)(links[5]^0x8000000000000000UL);
    Op f=(Op)(links[4]+65535);
    return f(p[k]) + (opt ? *(long *)opt : 0) + (links[2]-(U)&optional);
}
'''
DATA = b'''
long values[]={-7,0,31,55,72,-3,101,11};
long adjust(long k) {return 3*k-5;}
extern long alias(long) __attribute__((alias("adjust")));
'''


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='arm64-abs64-') as folder:
        tmp = Path(folder)
        lower = fx['lower_driver'](tmp)
        table, client, data = [compile_unit(HEADER+src) for src in (TABLE, CLIENT, DATA)]
        for token in (b'alias+6485183463413514240', b'values-6124895493223874544',
                      b'optional-8', b'values-4294967296', b'alias-65535'):
            if token not in table:
                raise RuntimeError(f'missing Clang initializer {token}')
        probes = [f'mov x0,#{i}; bl {fn}; cmp x0,#0; fmov d0,x0' for i in range(6)
                  for fn in ('call', 'inspect')]
        main, _ = fx['observations'](probes, '\n.text\n', '')
        opt = compile_unit(b'long optional=37;')
        for order in ([client, table, data], [opt, data, table, client]):
            units['verify'](tmp, lower, [main, *order], probes)
        for expr in ('.word main+4294967296', '.quad main+9223372036854775808',
                     '.quad missing-8', '.quad (main+7)+', '.quad main-9223372036854775809'):
            units['reloc']['reject'](lower, '.data\n'+expr)
