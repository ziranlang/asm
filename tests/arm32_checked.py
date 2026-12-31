"""Fortified memory builtins lowered to ARM libc calls by Clang."""
from pathlib import Path
from signal import SIGABRT
from subprocess import run
from tempfile import TemporaryDirectory

from arm32_memory import REFERENCE
from arm32_units import BUILD, CLANG, HERE, START, compile_unit, verify

RUNTIME = REFERENCE + b'''
void *__memcpy_chk(byte *d,const byte *s,unsigned n,unsigned size){
    if(n>size)__builtin_trap(); return memcpy(d,s,n);
}
void *__memmove_chk(byte *d,const byte *s,unsigned n,unsigned size){
    if(n>size)__builtin_trap(); return memmove(d,s,n);
}
void *__memset_chk(byte *d,int c,unsigned n,unsigned size){
    if(n>size)__builtin_trap(); return memset(d,c,n);
}
'''
PROGRAM = '''
extern int getchar(void);
unsigned char dest[64], src[64];
int main(void){
    unsigned n=getchar();
    for(unsigned i=0;i<64;++i) src[i]=i*11+7;
    unsigned char *p=__builtin___memcpy_chk(dest,src,n,64);
    unsigned char *q=__builtin___memmove_chk(p+1,p,n,63);
    unsigned char *r=__builtin___memset_chk(q+2,0x1cb,n,61);
    unsigned h=0;
    for(unsigned i=0;i<64;++i)h=h*31+dest[i];
    return h+(r!=dest+3);
}
'''


def oversized(tmp):
    for name in ('__memcpy_chk', '__memmove_chk', '__memset_chk'):
        text = f""".syntax unified
.arm
.global main
main:
    mov r0,#256
    mov r1,#512
    mov r2,#9
    mov r3,#8
    b {name}
""".encode()
        code = run([tmp / 'lower'], input=text, check=True, stdout=-1).stdout
        run(['cc', '-std=c99', '-x', 'c', '-', '-o', tmp / 'host'], input=code, check=True)
        result = run([tmp / 'host'], cwd=tmp, capture_output=True, timeout=5)
        assert result.returncode == -SIGABRT, (name, result)
        src, image = tmp / 'bad.arm.s', tmp / 'bad.zx'
        src.write_bytes(text)
        run([BUILD / 'ziran-compile', 'build', src, '--target', 'zx', '-o', image],
            check=True, stdout=-1)
        src.unlink()
        result = run([BUILD / 'ziran-run', image], cwd=tmp, capture_output=True, timeout=5)
        assert result.returncode == -SIGABRT, (name, result)


def suite(tmp):
    runtime = compile_unit('arm', RUNTIME.decode(), '-O1', '-fno-builtin')
    run(CLANG + ['-x', 'assembler', '-c', '-', '-o', tmp / 'start.o'],
        input=START + runtime, check=True)
    run(['cc', '-std=c99', '-Wall', '-Wextra', '-Werror', HERE / 'arm32.c',
         '-o', tmp / 'lower'], check=True)
    count = 0
    for mode in ('arm', 'thumb'):
        for opt in ('-O0', '-O2', '-Oz'):
            unit = compile_unit(mode, PROGRAM, opt)
            assert all(b'__mem' + op + b'_chk' in unit for op in (b'cpy', b'move', b'set'))
            count += verify(tmp, [unit], [0, 1, 2, 7, 31, 60, 61])
    oversized(tmp)
    print(f'{count} fortified cases matched QEMU, C99 and both saved ZX paths; 3 oversized writes stopped')


if __name__ == '__main__':
    with TemporaryDirectory(prefix='arm32-checked-') as folder:
        suite(Path(folder))
