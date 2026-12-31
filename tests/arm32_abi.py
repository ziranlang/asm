"""AAPCS base and VFP argument/return conventions across ARM/Thumb objects."""
from pathlib import Path
from subprocess import run
from tempfile import TemporaryDirectory

from arm32_units import CLANG, HERE, START, compile_unit, verify
from arm32_varargs import ALIGNED, FORWARD

TYPES = '''
typedef unsigned long long U;
typedef union {double d; U bits;} Bits;
typedef struct {double a,b;} Pair;
typedef struct {unsigned tag; double d; U tail;} Record;
'''
PAIR = TYPES + '''
Pair swap(double a, unsigned tag, double b, U extra){
    return (Pair){tag&1 ? b:a, tag&1 ? a:b};
}
'''
PAIRS = TYPES + '''
extern int getchar(void),putchar(int);
extern Pair swap(double,unsigned,double,U);
Pair (*volatile cb)(double,unsigned,double,U)=swap;
int main(void){
    unsigned x=getchar();
    Pair a=cb(1.375,x,-9.0,0x1122334455667788ULL);
    Pair b=cb(a.b,x+1,a.a,0xabcdef0123456789ULL);
    Bits values[4]={{a.a},{a.b},{b.a},{b.b}};
    for(unsigned i=0;i<4;i++)for(unsigned j=0;j<8;j++)putchar(values[i].bits>>(8*j)&255);
    return x;
}
'''
RECORD = TYPES + '''
Record gather(unsigned tag,...){
    __builtin_va_list ap;
    __builtin_va_start(ap,tag);
    double a=__builtin_va_arg(ap,double);
    U m=__builtin_va_arg(ap,U);
    double b=__builtin_va_arg(ap,double);
    U n=__builtin_va_arg(ap,U);
    __builtin_va_end(ap);
    return (Record){tag,tag&1?a:b,m^n};
}
'''
RECORDS = TYPES + '''
extern int getchar(void),putchar(int);
extern Record gather(unsigned,...);
Record (*volatile cb)(unsigned,...)=gather;
int main(void){
    unsigned x=getchar();
    Record r=cb(x,1.375,((U)x<<32)|0xdeadbeefu,-9.0,0xabcddcba12345678ULL);
    Bits d={r.d};
    for(unsigned j=0;j<8;j++){
        putchar(d.bits>>(8*j)&255);
        putchar(r.tail>>(8*j)&255);
    }
    return r.tag;
}
'''


def units():
    for abi in ('hard', 'softfp', 'soft'):
        for mode, other in [('arm', 'thumb'), ('thumb', 'arm')]:
            for opt in ('-O2', '-O0'):
                for kind, sender, receiver in [('pair', PAIRS, PAIR), ('record', RECORDS, RECORD),
                                               ('variadic', FORWARD.replace('-9.125', '-9.0'), ALIGNED)]:
                    flags = (opt, '-mfpu=vfpv3-d16', '-mfloat-abi=' + abi)
                    caller = compile_unit(mode, sender, *flags)
                    reader = compile_unit(other, receiver, *flags)
                    assert b'blx\t' in caller
                    assert (b'.eabi_attribute\t28, 1' in caller) == (abi == 'hard')
                    if abi == 'hard' and opt == '-O2' and kind == 'pair':
                        assert b'.vsave' in caller and b'vpush' in caller and b'vpop' in caller
                    yield (abi, mode, opt, kind), [caller, reader]


BAD = ('', '{}', 'd8', '{s8}', '{d-1}', '{d32}', '{d11-d8}', '{d8,d10}',
       '{d8,d8}', '{d8,}', '{d8-d9-d10}', '{d8}!', '{d8} extra')


def suite(tmp):
    run(CLANG + ['-x', 'assembler', '-c', '-', '-o', tmp / 'start.o'], input=START, check=True)
    module = HERE.parent
    run(['cc', '-std=c99', '-Wall', '-Wextra', '-Werror', '-I', module, '-x', 'c', '-',
         module / '../elf/ziran_elf.c', '-lm', '-o', tmp / 'lower'], check=True,
        input=b'#include "ziran_asm.c"\n#include "tests/arm32.c"\n')
    for regs in BAD:
        text = f'main: .fnstart; .vsave {regs}; bx lr; .fnend'.encode()
        result = run([tmp / 'lower'], input=text, capture_output=True)
        assert result.returncode == 1 and b'ARM line' in result.stderr and not result.stdout, regs
    count = 0
    for name, pair in units():
        try:
            count += verify(tmp, pair, [0, 1, 128, 255])
        except Exception:
            print(name)
            raise
    print(f'{count} AAPCS cases matched QEMU, C99 and both saved ZX paths; {len(BAD)} rejections')


if __name__ == '__main__':
    with TemporaryDirectory(prefix='arm32-abi-') as folder:
        suite(Path(folder))
