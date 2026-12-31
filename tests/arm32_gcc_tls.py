"""GNU ARM TLS pools against the statically linked PT_TLS template."""
from pathlib import Path
from subprocess import run
from tempfile import TemporaryDirectory

from arm32_gcc_pic import gcc
from arm32_tls import CLANG, HERE, SETUP, START, compile_unit, verify

WORKER = '''
#define TLS __thread __attribute__((tls_model("MODEL")))
TLS unsigned values[8] = {3, 5, 7, 11};
static TLS unsigned bias = 17;
static TLS unsigned count __attribute__((aligned(32)));
unsigned update(unsigned x){count++;return (values[3]+=x)+count+bias++;}
'''
MAIN = '''
extern int getchar(void),putchar(int);
extern unsigned update(unsigned);
extern _Thread_local unsigned values[];
_Thread_local unsigned prefix[3]={17,19,23};
int main(void){
    unsigned n=getchar();
    values[3]+=prefix[1];
    unsigned a=update(n), b=update(9);
    putchar(a);putchar(b);return values[3]+a*3+b*7;
}
'''
MODELS = {'local-exec': ('LE32',), 'initial-exec': ('IE32',),
          'global-dynamic': ('GD32',), 'local-dynamic': ('LDM32', 'LDO32')}
BAD = ('.word main(tpoff)', '.word unknown(tlsldo)', '.word t(tpoff)+4',
       '.word t(tlsgd)', '.word t(tlsdesc) + (. - pc0 - 8)',
       '.word t(tlsgd) + (. - pc0 - 4)', '.word main(tlsgd) + (. - pc0 - 8)',
       '.word t(tlsldm) + (. - missing - 8)', '.word t(gottpoff) + (. - pc0 - 8)',
       '.word t(tlsgd) + (. - pc0 - 8) + 4', '.word t(tlsgd) + (other - pc0 - 8)',
       '.data; .word t(tlsgd) + (. - pc0 - 8)', '.tbss; .set bad,. + 4; .zero 4',
       'fake: add r0,pc,#8; .word t(tlsgd) + (. - fake - 8)',
       '.thumb; fake: add r0,pc; .word t(tlsgd) + (. - fake - 8)',
       '.tdata; .set bad,. + -1; .word 7')


if __name__ == '__main__':
    with TemporaryDirectory(prefix='arm32-gcc-tls-') as folder:
        tmp = Path(folder)
        run(['cc', '-std=c99', '-Wall', '-Wextra', '-Werror', HERE / 'arm32.c',
             '-o', tmp / 'lower'], check=True)
        startup = START.replace(b'_start: bl main', b'_start:\n' + SETUP + b'    bl main')
        run(CLANG + ['-x', 'assembler', '-c', '-', '-o', tmp / 'start.o'], input=startup, check=True)
        for text in BAD:
            source = '.arm; main: bx lr; pc0: add r0,pc,r0; '+text+'; .tdata; t: .word 3'
            bad = run([tmp / 'lower'], input=source.encode(), capture_output=True)
            assert bad.returncode == 1 and b'ARM line' in bad.stderr and not bad.stdout, text
        count = 0
        for mode, other in [('arm', 'thumb'), ('thumb', 'arm')]:
            main = compile_unit(other, MAIN, '-ftls-model=initial-exec')
            for model, kinds in MODELS.items():
                worker = gcc(mode, WORKER.replace('MODEL', model), '-O2')
                assert b'.LANCHOR' in worker and b'.tbss' in worker
                for units in ([main, worker], [worker, main]):
                    count += verify(tmp, units, [0, 1, 127, 128, 255])
                    obj = tmp / f'unit{units.index(worker)}.o'
                    relocs = run(['readelf', '-Wr', obj], check=True, stdout=-1).stdout
                    for kind in kinds:
                        assert ('R_ARM_TLS_'+kind).encode() in relocs, (mode, model, relocs)
        print(f'{count} GNU TLS cases matched QEMU, C99 and both saved ZX paths; {len(BAD)} rejections')
