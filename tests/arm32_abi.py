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
    Pair a=cb(1.375,x,-9.125,0x1122334455667788ULL);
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
    Record r=cb(x,1.375,((U)x<<32)|0xdeadbeefu,-9.125,0xabcddcba12345678ULL);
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
                cases = [('pair', PAIRS, PAIR), ('record', RECORDS, RECORD),
                         ('variadic', FORWARD, ALIGNED)]
                for kind, sender, receiver in cases:
                    flags = (opt, '-mfpu=vfpv3-d16', '-mfloat-abi=' + abi)
                    caller = compile_unit(mode, sender, *flags)
                    reader = compile_unit(other, receiver, *flags)
                    assert b'blx\t' in caller
                    assert (b'.eabi_attribute\t28, 1' in caller) == (abi == 'hard')
                    if abi == 'hard' and opt == '-O2' and kind == 'pair':
                        assert b'vldr\t' in caller and b', .LCPI' in caller
                        assert b'.vsave' in caller and b'vpush' in caller and b'vpop' in caller
                    yield (abi, mode, opt, kind), [caller, reader]


BAD = ('', '{}', 'd8', '{s8}', '{d-1}', '{d32}', '{d11-d8}', '{d8,d10}',
       '{d8,d8}', '{d8,}', '{d8-d9-d10}', '{d8}!', '{d8} extra')


def attributes(tmp):
    def unit(value, name, tag):
        attr = '' if value is None else f'.eabi_attribute {tag},{value}\n'
        body = 'b step' if name == 'main' else 'mov r0,#73; bx lr'
        return f'{attr}.file "{name}"\n.global {name}\n{name}: {body}\n'.encode()

    accepted = rejected = 0
    for a in (None, 0, 1, 2, 3):
        for b in (0, 1, 2, 3):
            pair = [unit(a, 'main', 'Tag_ABI_VFP_args'), unit(b, 'step', '0x1c')]
            if a in (None, 3, b) or b == 3:
                accepted += verify(tmp, pair, [0])
                continue
            for i, text in enumerate(pair):
                run(CLANG + ['-x', 'assembler', '-c', '-', '-o', tmp / f'attr{i}.o'],
                    input=text, check=True)
            link = run(['ld.lld-19', '-e', 'main', tmp / 'attr0.o', tmp / 'attr1.o',
                        '-o', tmp / 'bad'], capture_output=True)
            assert link.returncode and b'incompatible Tag_ABI_VFP_args' in link.stderr
            bad = run([tmp / 'lower'], input=b''.join(pair), capture_output=True)
            assert bad.returncode == 1 and b'ARM line' in bad.stderr and not bad.stdout
            rejected += 1
    for args in ('28', '28,4', '28,-1', '28,1,0', 'Tag_ABI_VFP_args,unknown'):
        text = f'.eabi_attribute {args}; main: bx lr'.encode()
        bad = run([tmp / 'lower'], input=text, capture_output=True)
        assert bad.returncode == 1 and b'ARM line' in bad.stderr and not bad.stdout
        rejected += 1
    return accepted, rejected


def setup(tmp):
    run(CLANG + ['-x', 'assembler', '-c', '-', '-o', tmp / 'start.o'], input=START, check=True)
    module = HERE.parent
    run(['cc', '-std=c99', '-Wall', '-Wextra', '-Werror', '-I', module, '-x', 'c', '-',
         module / '../elf/ziran_elf.c', '-lm', '-o', tmp / 'lower'], check=True,
        input=b'#include "ziran_asm.c"\n#include "tests/arm32.c"\n')


def suite(tmp):
    setup(tmp)
    for regs in BAD:
        text = f'main: .fnstart; .vsave {regs}; bx lr; .fnend'.encode()
        result = run([tmp / 'lower'], input=text, capture_output=True)
        assert result.returncode == 1 and b'ARM line' in result.stderr and not result.stdout, regs
    count, rejected = attributes(tmp)
    for name, pair in units():
        try:
            count += verify(tmp, pair, [0, 1, 2, 255])
        except Exception:
            print(name)
            raise
    print(f'{count} AAPCS cases matched QEMU, C99 and both saved ZX paths; {len(BAD)+rejected} rejections')


if __name__ == '__main__':
    with TemporaryDirectory(prefix='arm32-abi-') as folder:
        suite(Path(folder))
