"""AAPCS variadic calls spanning register saves and the incoming stack."""
from pathlib import Path
from subprocess import run
from tempfile import TemporaryDirectory

from arm32_units import CLANG, HERE, START, compile_unit, verify

TYPES = '''
typedef unsigned long long U;
typedef struct {unsigned a,b,c;} Triple;
typedef unsigned (*Callback)(unsigned,...);
'''
READER = TYPES + '''
unsigned fold(unsigned count,...) {
    __builtin_va_list args, copy;
    __builtin_va_start(args,count);
    __builtin_va_copy(copy,args);
    unsigned h=0;
    for(unsigned i=0;i<count;++i){
        unsigned x=__builtin_va_arg(args,unsigned);
        Triple t=__builtin_va_arg(args,Triple);
        U y=__builtin_va_arg(args,U);
        h=31*h+x+7*t.a+11*t.b+17*t.c+(unsigned)y+23*(unsigned)(y>>32);
    }
    h^=__builtin_va_arg(copy,unsigned);
    __builtin_va_end(copy);
    __builtin_va_end(args);
    return h;
}
'''
CALLER = TYPES + '''
extern int getchar(void);
extern unsigned fold(unsigned,...);
Callback volatile callback=fold;
int main(void){
    unsigned x=getchar();
    Triple t={x+3,x*5,x^231};
    U a=((U)(x*11+13)<<32)|(x*19+1);
    return callback(1+(x&1),x,t,a,x+7,t,a+0x100000001ULL);
}
'''


ALIGNED = TYPES + """
unsigned fold(unsigned tag,...) {
    __builtin_va_list args;
    __builtin_va_start(args,tag);
    union {double d; U bits;} first={__builtin_va_arg(args,double)};
    unsigned x=__builtin_va_arg(args,unsigned);
    U y=__builtin_va_arg(args,U);
    union {double d; U bits;} last={__builtin_va_arg(args,double)};
    __builtin_va_end(args);
    return tag+x+(unsigned)y+(unsigned)(y>>32)+(unsigned)(first.bits>>48)
           +7*(unsigned)(last.bits>>48);
}
"""
FORWARD = TYPES + """
extern int getchar(void);
extern unsigned fold(unsigned,...);
Callback volatile callback=fold;
int main(void){
    unsigned x=getchar();
    return callback(x,1.375f,x*3,((U)(x+17)<<32)|(x*9+3),-9.125);
}
"""


def suite(tmp):
    run(CLANG + ['-x', 'assembler', '-c', '-', '-o', tmp / 'start.o'], input=START, check=True)
    run(['cc', '-std=c99', '-Wall', '-Wextra', '-Werror', HERE / 'arm32.c',
         '-o', tmp / 'lower'], check=True)
    count = 0
    for mode, other in [('arm', 'thumb'), ('thumb', 'arm')]:
        for opt in ('-O0', '-O2', '-Oz'):
            for sender, receiver in [(CALLER, READER), (FORWARD, ALIGNED)]:
                caller = compile_unit(other, sender, opt, '-mfloat-abi=soft')
                reader = compile_unit(mode, receiver, opt, '-mfloat-abi=soft')
                assert b'blx\t' in caller
                count += verify(tmp, [caller, reader], [0, 1, 2, 31, 128, 255])
    print(f'{count} variadic cases matched QEMU, C99 and both saved ZX paths')


if __name__ == '__main__':
    with TemporaryDirectory(prefix='arm32-varargs-') as folder:
        suite(Path(folder))
