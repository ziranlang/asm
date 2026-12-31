"""Small struct return in r0 versus hidden pointer, with realigned callers."""
from pathlib import Path
from tempfile import TemporaryDirectory

from arm32_abi import compile_unit, setup, verify

CALLER = '''
extern int getchar(void),putchar(int);
extern Result make(unsigned,unsigned long long,unsigned);
Result (*volatile fn)(unsigned,unsigned long long,unsigned)=make;
int main(void){
    unsigned x=getchar();
    __attribute__((aligned(32))) volatile Result r=fn(x,((unsigned long long)x<<32)|17,x+1);
    for(unsigned i=0;i<sizeof r;i++)putchar(r.bytes[i]);
    return ((unsigned)&r&31)+x;
}
'''
CALLEE = '''
Result make(unsigned x,unsigned long long y,unsigned z){
    Result r;
    for(unsigned i=0;i<sizeof r;i++)r.bytes[i]=x*17+i*z+(unsigned)y+3*(unsigned)(y>>32);
    return r;
}
'''


def suite(tmp):
    setup(tmp)
    count = 0
    for mode, other in [('arm', 'thumb'), ('thumb', 'arm')]:
        for opt in ('-O0', '-O2', '-Oz'):
            for size in (3, 4, 5, 17):
                header = f'typedef struct {{unsigned char bytes[{size}];}} Result;\n'
                caller = compile_unit(mode, header + CALLER, opt, '-mfloat-abi=soft')
                callee = compile_unit(other, header + CALLEE, opt, '-mfloat-abi=soft')
                assert b'blx\t' in caller
                count += verify(tmp, [caller, callee], [0, 1, 128, 255])
    print(f'{count} aligned struct returns matched QEMU, C99 and both saved ZX paths')


if __name__ == '__main__':
    with TemporaryDirectory(prefix='arm32-returns-') as folder:
        suite(Path(folder))
