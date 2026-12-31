"""PIC arrays, protected exports and biased external callback addresses."""
import os
from pathlib import Path
import runpy
import tempfile

memory = runpy.run_path(str(Path(__file__).with_name('arm64-memory.py')))
units = memory['units']
fx = units['fx']
clang = units['compile_unit']
HEADER = b'''
typedef unsigned long U;
typedef long (*Op)(long);
typedef void *(*Copy)(void *,const void *,U);
extern void *memcpy(void *,const void *,U);
extern long apply(long) __attribute__((visibility("protected")));
extern long values[] __attribute__((visibility("protected")));
extern long maybe(long) __attribute__((weak));
extern long extra[] __attribute__((weak));
'''
TABLE = b'''
U entries[] = {(U)(values+2), (U)apply+12, (U)maybe-20, (U)extra+8,
               (U)memcpy+8192, (U)memcpy-16};
'''
CLIENT = b'''
extern U entries[];
long invoke(U i) {
    Op f = (Op)(entries[1]-12), g = (Op)(entries[2]+20);
    long *p = (long *)entries[0], *q = (long *)(entries[3]-8);
    long result = f(p[i]);
    if (g) result += g(i);
    if (q) result ^= q[i];
    return result + 13*(g==maybe) + 17*(q==extra) + 23*(f==apply) + 31*(p==values+2);
}
long copy_one(U i) {
    Copy copy = (Copy)((i&1) ? entries[4]-8192 : entries[5]+16);
    long result;
    void *out = copy(&result,values+i,sizeof(result));
    return result + 37*(copy==memcpy) + 53*(out==&result);
}
'''
DEFINITIONS = b'''
long values[]={-3,41,-73,5,9,113,24,-57};
long apply(long x) {return x*7+13;}
'''
OPTIONAL = b'''
long extra[]={55,-73,2,5,67,31};
long maybe(long x) {return x*11-33;}
'''


def gcc(source):
    cc = os.environ.get('AARCH64_GCC', 'aarch64-linux-gnu-gcc')
    args = ['-quiet'] if Path(cc).name == 'cc1' else ['-S', '-x', 'c']
    return fx['checked'](cc, *args, '-O2', '-ffreestanding', '-fPIC', '-fno-plt',
                         '-', '-o', '-', data=source)


def compare(tmp, lower, producer, consumer):
    table = producer(HEADER + TABLE)
    client = consumer(HEADER + CLIENT)
    data = producer(HEADER + DEFINITIONS)
    optional = consumer(OPTIONAL)
    for token in (b'memcpy+8192', b'memcpy-16', b'maybe-20', b'extra+8', b'values+16'):
        if token not in table:
            raise RuntimeError(f'missing PIC initializer {token}')
    if b'.protected' not in data or b':got:maybe' not in client or b'blr' not in client:
        raise RuntimeError('missing protected exports, weak GOT or indirect calls')
    probes = [f'mov x0,#{i}; bl {fn}; cmp x0,#0; fmov d0,x0'
              for i in range(6) for fn in ('invoke', 'copy_one')]
    main, _ = fx['observations'](probes, '\n.text\n', '')
    reference = [clang(memory['REFERENCE'])]
    for objects in ([client, table, data], [optional, data, table, client]):
        units['verify'](tmp, lower, [main, *objects], probes, reference=reference)


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='arm64-pic-external-') as folder:
        tmp = Path(folder)
        lower = fx['lower_driver'](tmp)
        compare(tmp, lower, clang, gcc)
        compare(tmp, lower, gcc, clang)
