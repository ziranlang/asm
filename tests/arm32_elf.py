"""ARM ELF unwind records and signed PREL31 data relocations under LLD."""
from pathlib import Path
from subprocess import run
from tempfile import TemporaryDirectory

from arm32_got import CLANG, compile_unit, setup, verify

CALLER = '''
extern int getchar(void),putchar(int);
extern unsigned worker(unsigned), read_table(unsigned);
unsigned cb(unsigned x){return x*11+7;}
int main(void){
    unsigned x=getchar(),v=read_table(x);
    putchar(v);putchar(v>>8);putchar(v>>16);putchar(v>>24);
    return worker(x);
}
'''
WORKER = '''
extern unsigned cb(unsigned);
unsigned worker(unsigned x){volatile unsigned y=cb(x);return y+x;}
'''


def table(mode):
    return f'''.file "relocations.s"
.syntax unified
.{mode}
.text
.global read_table
.type read_table,%function
{'.thumb_func' if mode == 'thumb' else ''}
read_table:
    .fnstart
    .personalityindex 0
    ldr r1,.Lpool
    ldr r0,[r1,r0,lsl #2]
    bx lr
    .fnend
.balign 4
.Lpool: .word words
.data
.balign 4
.global before, after
before: .word 33
private: .word 19
words:
    .word before(prel31),before(prel31)-4,private(prel31)-4,private(prel31)-8
    .word after(PREL31),after(prel31)+4,after(prel31)-.,after(prel31)-words
    .word (before(prel31)-words)-8,(after(prel31)-words)-8
    .word before-words,after-words,after-.,before-.
    .word before(prel31)+1073741823,after(prel31)-1073741824
    .word low(prel31)-1073741824
.global low
low: .word high(prel31)+1073741819
.global high
high: .word 91
after: .word 55
    .byte before-words,after-words
    .short before-words
    .word (words(prel31)-words)-8
.global lower_limit
lower_limit: .word lower_limit(prel31)-1073741824
'''.encode()


BAD = ('.fnstart', '.fnend', '.fnstart; .fnstart; .fnend', '.cantunwind',
       '.fnstart; .cantunwind; .personalityindex 1; .fnend',
       '.fnstart; .personalityindex 3; .fnend', '.fnstart; .pad #3; .fnend',
       '.fnstart; .file "new.s"; .fnend', '.fnstart; .setfp pc,sp; .fnend',
       '.fnstart; .handlerdata; .fnend', '.fnstart; .personality handler; .fnend',
       '.section .ARM.exidx,"a",%progbits; .word 0,1',
       '.section .ARM.extab.text,"a",%progbits; .word 0',
       '.word __exidx_start', '.word __exidx_end', '.word main(prel31)',
       '.data; x: .word 1; .short x(prel31)', '.data; x: .word x(prel31)+1073741824',
       '.data; x: .word x(prel31)-1073741825', '.data; .word missing(prel31)',
       '.data; .word x(prel31)+1073741823; .global x; x: .word 1',
       '.data; .global x; x: .word 1; .word x(prel31)-1073741824',
       '.data; x: .word 1; .section .rodata; .word x(prel31)',
       '.data; x: .word 1; .section .rodata; y: .word x-y',
       '.data; x: .space 129; y: .byte x-y', '.data; x: .space 128; y: .byte y-x',
       '.data; x: .word x(prel31)+4+1', '.tdata; x: .word x(prel31)')


def readelf(path):
    return run(['readelf', '-Wru', path], check=True, capture_output=True).stdout


def check_exceptions(tmp, mode):
    source = b'extern int work(); int guard(){try{return work();}catch(...){return -1;}}'
    unit = run(CLANG + ['-m'+mode, '-O2', '-fPIC', '-fexceptions', '-S', '-x', 'c++',
                        '-', '-o', '-'], input=source, check=True, stdout=-1).stdout
    assert b'.personality' in unit and b'.handlerdata' in unit
    obj = tmp / 'catch.o'
    run(CLANG + ['-x', 'assembler', '-c', '-', '-o', obj], input=unit, check=True)
    assert b'__gxx_personality_v0' in readelf(obj)
    bad = run([tmp / 'lower'], input=unit, capture_output=True)
    assert bad.returncode == 1 and not bad.stdout and b'ARM line' in bad.stderr


def check_overflow(tmp):
    for text in BAD:
        if '.global x' not in text:
            continue
        obj = tmp / 'overflow.o'
        run(CLANG + ['-x', 'assembler', '-c', '-', '-o', obj], input=text.encode(), check=True)
        bad = run(['ld.lld-19', '-m', 'armelf_linux_eabi', obj, '-o', tmp / 'overflow'],
                  capture_output=True)
        assert bad.returncode and b'R_ARM_PREL31' in bad.stderr and b'out of range' in bad.stderr


if __name__ == '__main__':
    with TemporaryDirectory(prefix='arm32-elf-') as folder:
        tmp = Path(folder)
        setup(tmp)
        for text in BAD:
            bad = run([tmp / 'lower'], input=('main: bx lr; '+text).encode(), capture_output=True)
            assert bad.returncode == 1 and b'ARM line' in bad.stderr and not bad.stdout, text
        check_overflow(tmp)
        count = 0
        for mode, other in [('arm', 'thumb'), ('thumb', 'arm')]:
            check_exceptions(tmp, mode)
            main = compile_unit(other, CALLER)
            for opts in [('-funwind-tables', '-fno-omit-frame-pointer'), ('-fno-unwind-tables',)]:
                worker = compile_unit(mode, WORKER, *opts)
                count += verify(tmp, [main, worker, table(mode)], range(23))
                obj = readelf(tmp / 'unit1.o')
                assert b'.rel.ARM.exidx' in obj and b'R_ARM_PREL31' in obj
                assert b'R_ARM_PREL31' in readelf(tmp / 'unit2.o')
                linked = readelf(tmp / 'native')
                assert b'.ARM.exidx' in linked and b'cantunwind' in linked
                if opts[0] == '-funwind-tables':
                    assert b'.ARM.extab' in obj and b'Compact model index: 1' in linked
                else:
                    assert b'cantunwind' in obj
        print(f'{count} ARM ELF cases matched QEMU, C99 and both saved ZX paths; {len(BAD)+2} rejections')
