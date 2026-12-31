"""ELF pointer tables with externally defined data, weak entries and callbacks."""
from pathlib import Path
from subprocess import run
from tempfile import TemporaryDirectory

from arm32_gcc_pic import compile_unit, gcc, setup, verify

TYPES = '''
typedef int (*Callback)(int);
typedef struct {unsigned *p; Callback call;} Slot;
'''
MAIN = TYPES + '''
extern int getchar(void);
extern Slot slots[];
extern unsigned values[], optional[] __attribute__((weak));
extern int step(int), extra(int) __attribute__((weak));
int main(void){
    unsigned x=getchar();
    Slot *s=&slots[x&3];
    if(slots[0].p!=values+1 || slots[1].p!=values+3 || slots[0].call!=step)return 211;
    if(slots[2].call!=extra || (unsigned)slots[2].p!=(unsigned)optional+8)return 213;
    if(!s->call)return 37;
    unsigned v=s->call(x);
    if((x&3)!=2 || optional){*s->p+=v;v+=*s->p;}
    return v;
}
'''
TABLE = TYPES + '''
extern unsigned values[], optional[] __attribute__((weak));
extern int step(int), extra(int) __attribute__((weak)), putchar(int);
Slot slots[]={ {values+1,step}, {values+3,step}, {optional+2,extra}, {values+2,putchar} };
'''
DATA = '''
__attribute__((visibility("protected"))) unsigned values[]={2,7,19,31};
__attribute__((visibility("protected"))) int step(int x){return x*11+values[1];}
'''
OPTIONAL = '''
unsigned optional[]={9,17,25};
int extra(int x){return x+optional[2];}
'''

BAD = ('.protected', '.protected missing', '.word unknown+8', '.weak x; .word x+bad', '.weak x; .word x+4294967296',
       '.weak x; .word x-2147483649', '.weak x; .short x+8', '.weak x; ldr r0,x+8',
       '.weak x; bl x+8', '.weak putchar; .word putchar+4',
       '.weak x; .file "other.s"; .word x+8', '.weak x; x: bx lr; .word x+4')


def suite(tmp):
    setup(tmp)
    for expr in BAD:
        result = run([tmp / 'lower'], input=f'main: bx lr; {expr}'.encode(), capture_output=True)
        assert result.returncode == 1 and b'ARM line' in result.stderr and not result.stdout, expr
    # The static linker applies even negative ABS32 addends to S=0.
    signed = b'''.syntax unified
.arm
.global main
.weak absent
main:
    ldr r0, offsets
    ldr r1, offsets+4
    eor r0,r0,r1
    bx lr
.align 2
offsets: .word absent-7, absent+11
'''
    count = verify(tmp, [signed], [0])
    for mode, other in [('arm', 'thumb'), ('thumb', 'arm')]:
        for compiler, provider in [(compile_unit, gcc), (gcc, compile_unit)]:
            main = provider(other, MAIN, '-O2')
            table = compiler(mode, TABLE, '-O2')
            data = compiler(mode, DATA, '-O2')
            assert b'.protected' in data
            optional = provider(other, OPTIONAL, '-O2')
            assert b'optional+8' in table and b'values+12' in table and b'blx' in main
            for definitions in ([], [optional]):
                units = [main, table, data, *definitions]
                for order in (units, units[::-1]):
                    count += verify(tmp, order, [0, 1, 2, 3, 126, 127, 254, 255])
    print(f'{count} external table cases matched QEMU, C99 and both saved ZX paths; {len(BAD)} rejections')


if __name__ == '__main__':
    with TemporaryDirectory(prefix='arm32-external-') as folder:
        suite(Path(folder))
