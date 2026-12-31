"""Relative virtual methods and signed jump tables across real ELF objects."""
from pathlib import Path
import runpy
import signal
import tempfile

units = runpy.run_path(str(Path(__file__).with_name('arm64-units.py')))
fx = units['fx']
HEADER = b'''
struct Base { virtual long left(long); virtual long right(long); };
extern Base item;
'''
OBJECT = b'''
long Base::left(long x) { return x*3; }
long Base::right(long x) { return x+9; }
Base item;
'''
CALLER = b'''
extern "C" long pair_call(Base *p,long x) { return p->left(x)+p->right(x); }
extern "C" long tail_call(Base *p,long x) { return p->right(x); }
'''
TABLE = b'''.file "relative.s"
.text
.global by_table
by_table:
    adr x8, offsets
    ldrsw x9, [x8,x1,lsl #2]
    add x8,x8,x9
    br x8
.global by_field
by_field:
    adr x8, fields
    add x8,x8,x1,lsl #3
    ldr x9,[x8]
    add x8,x8,x9
    br x8
lower:
    sub x0,x0,#13
    ret
.global by_count
by_count:
    adr x8,counts
    ldrsb x9,[x8,x1]
    adr x8,by_count
    add x8,x8,x9,lsl #2
    br x8
.global by_half
by_half:
    adr x8,halves
    ldrsh x9,[x8,x1,lsl #1]
    adr x8,by_count
    add x8,x8,x9
    br x8
higher:
    add x0,x0,#53
    ret
.section .rodata
.p2align 3
fields: .xword first-.,second-.
offsets:
1: .word first-1b,second-offsets
halves: .hword lower-by_count,higher-by_count
counts: .byte (lower-by_count)/4,(higher-by_count)/4
'''


def cpp(source):
    return fx['checked'](*fx['CLANG'], '-O2', '-fPIC', '-ffreestanding', '-fno-rtti',
                         '-fno-exceptions', '-fexperimental-relative-c++-abi-vtables',
                         '-S', '-x', 'c++', '-', '-o', '-', data=HEADER+source)


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='arm64-indirect-') as folder:
        tmp = Path(folder)
        lower = fx['lower_driver'](tmp)
        obj, caller = cpp(OBJECT), cpp(CALLER)
        assert b'@PLT-.L_ZTV' in obj and b'ldrsw\t' in caller and b'blr\t' in caller and b'br\t' in caller
        funcs = units['compile_unit'](b'long first(long x){return x-5;} long second(long x){return x*7;}')
        probes = [f'adrp x0,:got:item; ldr x0,[x0,:got_lo12:item]; mov x1,#{x}; bl {fn}; fmov d0,x0'
                  for x in (-7, 0, 1, 81) for fn in ('pair_call', 'tail_call')]
        probes += [f'mov x0,#{x}; mov x1,#{i}; bl {fn}; fmov d0,x0' for x in (-11, 0, 37)
                   for i in (0, 1) for fn in ('by_table', 'by_field', 'by_count', 'by_half')]
        main, _ = fx['observations'](probes, '\n.text\n', '')
        for order in ([caller, obj, TABLE, funcs], [funcs, TABLE, obj, caller]):
            units['verify'](tmp, lower, [main, *order], probes)
        for body in ('.word unknown-.', '.word (main@PLT-x)-bad', '.word (x@PLT-x)-8',
                     '.hword main-x', '.word (main@PLT-x)>>2', '.word (main-x)-999999',
                     '.word main@WRONG-x', '.word (main-x)>>2', '.word (x-x)>>2'):
            units['reloc']['reject'](lower, '.data\nx: '+body)
        units['reloc']['reject'](lower, 'later: ret\n.data\n.byte (main-later)>>2')
        saved = runpy.run_path(str(Path(__file__).with_name('arm64-atomic.py')))['saved']
        for body in ('br xzr', 'blr xzr', 'adr x1,main; add x1,x1,#1; br x1',
                     'adr x1,obj; blr x1; .data; obj: .quad 1; .text'):
            if saved(tmp, body).returncode != -signal.SIGABRT:
                raise RuntimeError(f'accepted invalid target: {body}')
