"""Clang global merging, interior pointers and per-object offset aliases."""
from pathlib import Path
import runpy
import tempfile

units = runpy.run_path(str(Path(__file__).with_name('arm64-units.py')))
fx = units['fx']
SOURCE = b'''
struct A { unsigned char pad[8], bytes[64]; unsigned long long tail; };
struct A a={{1},{3,5,8,13,21,34,55,89},0x1122334455667788ULL},
         b={{2},{4,5,10,0,6,7,9},42};
unsigned char *p=a.bytes+3,*q=b.bytes+2;
long sample(long i) {return a.bytes[i]+b.bytes[i]+*p+*q;}
'''
CONSTANTS = b'''
const unsigned char alpha[16]={255,17,5,99},beta[16]={3,12,55,7,78};
const unsigned char *pa=alpha+1,*pb=beta+3;
long read_only(long i) { return alpha[i]+beta[i]+*pa+*pb; }
'''
CLIENT = b'''
extern unsigned char *p,*q;
extern struct A { unsigned char pad[8], bytes[64]; unsigned long long tail; } a,b;
extern const unsigned char field[], *ref;
long client(long i) {
    return (p-a.bytes)*100+(q-b.bytes)*10+field[i]+ref[i]+a.tail+b.tail;
}
'''
ALIAS = b'''.file "offset.s"
.data
.global field,ref
.set field,following-3
.set following,base+8
base:
.zero 5,49
.space 3,187
.skip 13,95
.p2align 3
ref: .xword ((base+2)+4)-3
'''
BAD = ('.set a,b+3\n.set b,a-3', '.set a,missing+4', '.set a,main+4',
       '.set a,x-65535\nx: .byte 0', '.zero 1,256', '.space 1,2,3',
       'x: .quad (x+8)+', 'x: .quad (x+8', 'x: .quad x+4)',
       'x: .quad x+9999999999999999999999', '.set a,(x+8\nx: .byte 1')


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='arm64-merged-') as folder:
        tmp = Path(folder)
        lower = fx['lower_driver'](tmp)
        for body in BAD:
            units['reloc']['reject'](lower, '.data\n' + body)
        flags = ('-Oz', '-fno-pic', '-mglobal-merge', '-mllvm', '-global-merge-on-external',
                 '-mllvm', '-global-merge-on-const')
        merged = units['compile_unit'](SOURCE, *flags)
        constants = units['compile_unit'](CONSTANTS, *flags)
        if b'.set beta, .L_MergedGlobals.1+16' not in constants or b')+3' not in constants:
            raise RuntimeError('Clang did not merge read-only arrays')
        for token in (b'.set b, .L_MergedGlobals+', b')+11', b')+10'):
            if token not in merged:
                raise RuntimeError(f'Clang did not merge {token}')
        client = units['compile_unit'](CLIENT)
        probes = [f'mov x0,#{i}; bl {fn}; fmov d0,x0'
                  for fn in ('client', 'sample', 'read_only') for i in range(12)]
        main, _ = fx['observations'](probes, '\n.text\n', '')
        for objects in ([client, merged, constants, ALIAS], [ALIAS, constants, merged, client]):
            units['verify'](tmp, lower, [main, *objects], probes)
