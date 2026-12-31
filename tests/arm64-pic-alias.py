"""ELF aliases keep their defining object even if a weak name is replaced."""
from pathlib import Path
import runpy
import tempfile

units = runpy.run_path(str(Path(__file__).with_name('arm64-units.py')))
fx = units['fx']
compile_unit = units['compile_unit']
HEADER = b'''
typedef long (*Op)(long);
typedef struct { Op fn; long *ptr; } Slot;
'''
PROVIDER = b'''
__attribute__((weak)) long original(long x) { return x*3+4; }
extern long local_name(long) __attribute__((alias("original")));
__attribute__((weak)) long items[4]={23,27,39,41};
extern long own[4] __attribute__((alias("items")));
Slot slots[]={{local_name,own+1},{original,items+2}};
'''
OVERRIDE = b'''
long original(long x) { return x*13-7; }
long items[4]={-13,-17,-19,-23};
'''
CLIENT = b'''
extern long original(long),local_name(long),items[],own[];
extern Slot slots[];
Slot external[]={{original,own+3},{local_name,items+1}};
long dispatch(long i) {
    Slot *s=(i&2 ? slots : external)+(i&1);
    long x=(*s->ptr)++;
    return s->fn(x)+own[1]*7+items[1]*11;
}
long same(long i) {
    return (slots[0].fn==slots[1].fn)+2*(slots[0].ptr==external[1].ptr)
           +4*(slots[i&1].fn==local_name)+8*(slots[i&1].fn==original);
}
'''


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='arm64-pic-alias-') as folder:
        tmp = Path(folder)
        lower = fx['lower_driver'](tmp)
        client, provider, override = [compile_unit(HEADER+body) for body in (CLIENT, PROVIDER, OVERRIDE)]
        for token in (b'.set local_name, original', b'.set own, items', b'.xword\town+8',
                      b'.xword\titems+16', b'.xword\tlocal_name'):
            if token not in provider:
                raise RuntimeError(f'Clang did not emit {token}')
        probes = [f'mov x0,#{i}; bl {fn}; cmp x0,#0; fmov d0,x0'
                  for i in range(8) for fn in ('same', 'dispatch')]
        main, _ = fx['observations'](probes, '\n.text\n', '')
        for order in ([client, provider, override], [override, provider, client], [provider, client]):
            units['verify'](tmp, lower, [main, *order], probes)
