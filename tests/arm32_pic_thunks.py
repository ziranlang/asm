"""Mixed ARM and Thumb PIC calls through secondary vtables and weak aliases."""
from pathlib import Path
from subprocess import run
from tempfile import TemporaryDirectory

from arm32_gcc_pic import compile_unit, gcc, setup, verify
from arm32_units import CLANG

CPP = '''
extern "C" unsigned step(unsigned);
struct A {virtual unsigned a(); unsigned x;};
struct B {virtual unsigned b(); unsigned y;};
struct C:A,B {unsigned a(); unsigned b();};
unsigned C::a(){return x;}
unsigned C::b(){return step(x+y);}
extern "C" unsigned visit(unsigned i){
    C c;c.x=i;c.y=17;B *volatile p=&c;return p->b();
}
'''
VISITOR = '''
extern unsigned values[];
extern unsigned visit(unsigned);
static unsigned hook(unsigned) __attribute__((weakref("extra")));
static unsigned opt[4] __attribute__((weakref("optional")));
unsigned (*volatile thunk)(unsigned)=hook;
unsigned *volatile table[]={values+3,opt+2};
unsigned apply(unsigned x){
    if((unsigned)table[1]!=(unsigned)opt+8)return 197;
    if(thunk)x+=thunk(x);
    if(opt)x+=*table[1];
    return visit(x+*table[0]);
}
'''


def cpp(mode, *flags):
    return run(CLANG + [*flags, '-m'+mode, '-fPIC', '-O2', '-fno-rtti', '-fno-exceptions',
                        '-ffreestanding', '-S', '-x', 'c++', '-', '-o', '-'],
               input=CPP.encode(), stdout=-1, check=True).stdout


MAIN = '''
extern int getchar(void),putchar(int);
extern unsigned apply(unsigned);
unsigned values[]={3,9,11,19};
unsigned step(unsigned x){return x*13+values[1];}
int main(void){unsigned v=apply(getchar());putchar(v);return v>>8;}
'''
OPTIONAL = '''
unsigned optional[]={1,3,23,7};
unsigned extra(unsigned x){return x*5+1;}
'''
RELATIVE = '-fexperimental-relative-c++-abi-vtables'


BAD = ('.weakref', '.weakref a', '.weakref a,b,c', '.weakref a,a',
       '.weakref a,b; .weakref b,a', '.weakref a,b+4', '.weakref 1,b',
       '.weakref a,b; .global a', '.weakref a,b; a: .word 1',
       '.weakref a,b; .word b', '.weakref a,b; .file "second"; .word a',
       '.weakref a,b; .word a+4294967296', '.weakref a,b; .word a-2147483649')
VTABLE = '.rodata; tab: .word 0,0; .word (main(prel31)-tab)-8'
BAD += tuple(VTABLE.replace(old, new) for old, new in (
    ('main', 'missing'), ('main', 'main+4'), ('-tab', '-missing'), ('-8', '-12'),
    ('-8', '-5'), ('-8', '-4294967296'), ('-8', '-8+1'), ('prel31', 'prel32'),
    ('.word (', '.short ('), ('.word (', '.data; .word (')))


def suite(tmp):
    setup(tmp)
    for text in BAD:
        bad = run([tmp / 'lower'], input=('main: bx lr; '+text).encode(), capture_output=True)
        assert bad.returncode == 1 and b'ARM line' in bad.stderr and not bad.stdout, text
    count = 0
    for mode, other in [('arm', 'thumb'), ('thumb', 'arm')]:
        main = compile_unit(other, MAIN)
        optional = compile_unit(mode, OPTIONAL)
        visitor = compile_unit(other, VISITOR, '-mlong-calls')
        assert b'optional+8' in visitor and b'values+12' in visitor
        weak = gcc(other, VISITOR, '-O2')
        assert b'.weakref' in weak and b'opt+8' in weak and b'opt(GOT)' in weak
        for flags in [(), (RELATIVE,), (RELATIVE, '-fvisibility=hidden')]:
            methods = cpp(mode, *flags)
            assert b'_ZThn8_N1C1bEv' in methods and b'blx' in methods
            assert (b'(prel31)' in methods) == bool(flags)
            for unit in (weak, visitor):
                for defs in [[], [optional]]:
                    count += verify(tmp, [main, unit, methods, *defs], [0, 1, 17, 127, 128, 255])
    return count


if __name__ == '__main__':
    with TemporaryDirectory(prefix='arm32-thunks-') as folder:
        count = suite(Path(folder))
        print(f'{count} PIC thunk cases matched QEMU, C99 and both saved ZX paths; {len(BAD)} rejections')
