"""Ten double arguments overflow d0-d7 before an indirect struct return."""
from pathlib import Path
from tempfile import TemporaryDirectory

from arm32_abi import RECORD, RECORDS, TYPES, compile_unit, setup, verify

SPILL = TYPES + """
PCS Pair select_pair(double a,double b,double c,double d,double e,double f,
                     double g,double h,double i,double j,unsigned index){
    return (Pair){index&1?h:a,index&2?i:j};
}
"""
SPILLS = TYPES + """
extern int getchar(void),putchar(int);
typedef PCS Pair Select(double,double,double,double,double,double,double,double,
                        double,double,unsigned);
extern Select select_pair;
Select *volatile pick=select_pair;
int main(void){
    unsigned x=getchar();
    Pair p=pick(1.25,2.5,3.75,4.5,5.25,6.5,7.75,8.5,9.125,-10.75,x);
    Bits a={p.a}, b={p.b};
    for(unsigned j=0;j<8;j++){
        putchar(a.bits>>(8*j)&255);
        putchar(b.bits>>(8*j)&255);
    }
    return x;
}
"""


def cross_abi(tmp):
    # Variadic functions always use the base standard, including when only
    # one of the two translation units uses the hard-float calling convention.
    count = 0
    for sender, receiver in [('hard', 'soft'), ('soft', 'hard'),
                             ('hard', 'softfp'), ('softfp', 'hard')]:
        for mode, other in [('arm', 'thumb'), ('thumb', 'arm')]:
            caller = compile_unit(mode, RECORDS, '-mfpu=vfpv3-d16', '-mfloat-abi=' + sender)
            reader = compile_unit(other, RECORD, '-mfpu=vfpv3-d16', '-mfloat-abi=' + receiver)
            assert b'blx\t' in caller
            count += verify(tmp, [caller, reader], [0, 1, 128, 255])
    return count


def suite(tmp):
    setup(tmp)
    count = cross_abi(tmp)
    for abi in ('hard', 'softfp', 'soft'):
        conventions = ['']
        if abi == 'hard':
            conventions.append('__attribute__((pcs("aapcs")))')
        for pcs in conventions:
            for mode, other in [('arm', 'thumb'), ('thumb', 'arm')]:
                for opt in ('-O2', '-O0'):
                    flags = (opt, '-mfpu=vfpv3-d16', '-mfloat-abi=' + abi)
                    caller = compile_unit(mode, SPILLS.replace('PCS', pcs), *flags)
                    reader = compile_unit(other, SPILL.replace('PCS', pcs), *flags)
                    assert b'blx\t' in caller
                    count += verify(tmp, [caller, reader], [0, 1, 2, 255])
    print(f'{count} spill cases matched QEMU, C99 and both saved ZX paths')


if __name__ == '__main__':
    with TemporaryDirectory(prefix='arm32-spills-') as folder:
        suite(Path(folder))
