"""Compare ARM TLS access with the PT_TLS block of separately linked objects."""
from pathlib import Path
from subprocess import run
from tempfile import TemporaryDirectory

from arm32_units import BUILD, CLANG, HERE, START, compile_unit, verify

# Linux freestanding startup. Locate PT_TLS using AT_PHDR and AT_PHNUM, copy
# its template after the ARM TCB and install TPIDRURO with ARM_set_tls.
SETUP = b'''
    ldr r0,[sp]
    add r0,sp,r0,lsl #2
    add r0,r0,#8
1:  ldr r1,[r0],#4
    cmp r1,#0
    bne 1b
    mov r3,#0
    mov r4,#0
2:  ldmia r0!,{r1,r2}
    cmp r1,#3
    moveq r3,r2
    cmp r1,#5
    moveq r4,r2
    cmp r1,#0
    bne 2b
3:  cmp r4,#0
    beq 9f
    ldr r1,[r3]
    cmp r1,#7
    beq 4f
    sub r4,r4,#1
    add r3,r3,#32
    b 3b
4:  ldr r1,[r3,#8]
    ldr r2,[r3,#16]
    ldr r4,[r3,#20]
    ldr r5,[r3,#28]
    cmp r4,#8192
    bhi 9f
    cmp r5,#64
    bhi 9f
    cmp r5,#8
    movlo r5,#8
    ldr r0,=block
    add r6,r0,r5
    ldr r3,=template_start
    str r6,[r3]
5:  cmp r2,#0
    beq 6f
    ldrb r3,[r1],#1
    strb r3,[r6],#1
    sub r2,r2,#1
    b 5b
6:  ldr r7,=0xf0005
    svc #0
    cmp r0,#0
    beq 7f
9:  udf #0
.bss
.balign 64
block: .zero 8256
template_start: .zero 4
.text
.global __aeabi_read_tp
.type __aeabi_read_tp,%function
__aeabi_read_tp:
    mrc p15,0,r0,c13,c0,3
    bx lr
.global __tls_get_addr
.type __tls_get_addr,%function
__tls_get_addr:
    ldr r1,[r0]
    cmp r1,#1
    bne 9b
    ldr r0,[r0,#4]
    ldr r1,=template_start
    ldr r1,[r1]
    add r0,r0,r1
    bx lr
7:
'''
DEFS = '''
_Thread_local int total=17;
_Thread_local int ticks __attribute__((aligned(32)));
_Thread_local int pad[520]={1,2,3};
_Thread_local int tail=-23;
int readback(void){return total ^ ticks ^ pad[2] ^ tail;}
'''
UPDATE = '''
extern _Thread_local int total, ticks, pad[], tail;
int update(int x){ticks++;pad[2]+=x;tail-=x;return (total+=x)+ticks+tail+pad[2];}
'''
MAIN = '''
extern int readback(void),update(int),getchar(void);
int main(void){int x=getchar();int a=readback();int b=update(x);int c=update(7);
    return a+3*b+5*c+readback();}
'''
BAD = ('.long main(TLSLDO)', '.long absent(TLSLDO)',
       '.section .custom,"awT",%nobits; .byte 1', '.section .custom,"awT",%note; .byte 1',
       '.section .tbss,"awT",%progbits; .word 7',
       'bl __tls_get_addr', 'anchor: add r0,pc,r0; here: .long main(TLSGD)-((anchor+8)-here)',
       'anchor: add r0,pc,r0; here: .long missing(TLSGD)-((anchor+8)-here)',
       'anchor: add r0,pc,r0; here: .long t(TLSGD)-((anchor+8)-here)+4; .tbss; t: .zero 4',
       'anchor: add r0,pc,r1; here: .long main(GOTTPOFF)-((anchor+8)-here)',
       'anchor: ldr r1,[pc,r1]; here: .long t(GOTTPOFF)-((anchor+4)-here); .tbss; t: .zero 4',
       'anchor: ldr r1,[pc,r1]; here: .long t(GOT_PREL)-((anchor+8)-here); .tbss; t: .zero 4',
       'anchor: ldr r1,[pc,r1]; here: .long t(GOTTPOFF)-((anchor+8)-anchor); .tbss; t: .zero 4',
       'mrc p15,#0,r1,c13,c0,#2', 'mrc p15,0,pc,c13,c0,3', 'mrc p14,0,r0,c13,c0,3',
       'mrc p15,0,r0,c13,c1,3', 'mrc p15,1,r0,c13,c0,3', '.thumb; mrc p15,0,sp,c13,c0,3',
       '.long absent(TPOFF)', '.data; a: .word 1; .long a(TPOFF)', '.long main(TPOFF)',
       '.tbss; .word 1', '.tbss; .ascii "x"', '.tbss; .space 4,1', '.tdata; .balign 3',
       '.tdata; .space 32768', 'ldr r0,=t; .tdata; t: .word 1', 'adr r1,t; .tbss; t: .zero 8')


def units(mode, model, tp):
    other = 'thumb' if mode == 'arm' else 'arm'
    update = compile_unit(mode, UPDATE, '-ftls-model=' + model, '-mtp=' + tp)
    definitions = compile_unit(other, DEFS, '-ftls-model=local-exec', '-mtp=' + tp)
    assert (b'__aeabi_read_tp' if tp == 'soft' else b'\tmrc\t') in definitions
    token = {'local-exec': b'(TPOFF)', 'initial-exec': b'(GOTTPOFF)'}.get(model, b'(TLSGD)')
    assert token in update
    if token == b'(TLSGD)':
        assert b'__tls_get_addr' in update
    return [compile_unit(mode, MAIN), update, definitions]


def reentry(tmp, mode):
    source = compile_unit(mode, '''
_Thread_local volatile int initialized=17, zero[8];
int main(void){initialized+=9;zero[3]++;return initialized+zero[3];}
''', '-ftls-model=initial-exec')
    code = run([tmp / 'lower'], input=source, check=True, stdout=-1).stdout
    # Run twice inside a single process and a single ZX invocation. A static
    # guest buffer would retain .tbss writes when the template omits zeros.
    code = code.replace(b'int main(void)', b'int guest(void)') + b'''
int main(void){int first=guest();int second=guest();return first!=27 || second!=27;}
'''
    host = tmp / 'twice'
    run(['cc', '-std=c99', '-x', 'c', '-', '-o', host], input=code, check=True)
    run([host], check=True)
    src, image = tmp / 'twice.c', tmp / 'twice.zx'
    src.write_bytes(code)
    run([BUILD / 'ziran-compile', 'build', src, '--target', 'zx', '-o', image], check=True)
    src.unlink()
    run([BUILD.parent / 'spec/zx-spec/build/zx01-check', image], check=True, stdout=-1)
    run([BUILD / 'ziran-run', image], check=True, timeout=5)


def sections(tmp, mode):
    source = '''
extern int getchar(void);
_Thread_local int x=3, y;
_Thread_local int z __attribute__((section(".cache_line"),aligned(64)))=7;
int main(void){int n=getchar();y+=n;z+=y;return x+y+z+((unsigned)&z&63);}
'''
    compiled = compile_unit(mode, source, '-ftls-model=initial-exec', '-fdata-sections')
    assert b'.cache_line,' in compiled and b'.tbss.y,' in compiled
    count = verify(tmp, [compiled], [0, 1, 127, 255])
    # Clang emits TLSGD even for -ftls-model=local-dynamic. Exercise the
    # alternate GNU module-base and offset pair against the ELF linker.
    asm = f'''.syntax unified
.text
.global main
.{mode}
{'.thumb_func' if mode == 'thumb' else ''}
main:
    push {{r4,lr}}
    ldr r0,pool
anchor:
    {'add r0,pc' if mode == 'thumb' else 'add r0,pc,r0'}
    bl __tls_get_addr
    ldr r1,offset
    ldr r0,[r0,r1]
    pop {{r4,pc}}
    .balign 4
pool: .long field(TLSLDM)-((anchor+{4 if mode == 'thumb' else 8})-pool)
offset: .long field(TLSLDO)
.section .tdata,"awT",%progbits
    .balign 4
    .word 11,13,17
field: .word 73
'''
    return count + verify(tmp, [asm.encode()], [0])


def suite(tmp):
    startup = START.replace(b'_start: bl main', b'_start:\n' + SETUP + b'    bl main')
    run(CLANG + ['-x', 'assembler', '-c', '-', '-o', tmp / 'start.o'], input=startup, check=True)
    run(['cc', '-std=c99', '-Wall', '-Wextra', '-Werror', HERE / 'arm32.c', '-o', tmp / 'lower'], check=True)
    for text in BAD:
        result = run([tmp / 'lower'], input=('main: bx lr; ' + text).encode(), capture_output=True)
        assert result.returncode == 1 and b'ARM line' in result.stderr and not result.stdout, text
    count = 0
    for mode in ('arm', 'thumb'):
        count += sections(tmp, mode)
        reentry(tmp, mode)
        for model in ('local-exec', 'initial-exec', 'global-dynamic', 'local-dynamic'):
            for tp in ('soft', 'cp15'):
                group = units(mode, model, tp)
                count += verify(tmp, group, (0, 1, 9, 127, 255))
    print(f'{count} ARM/Thumb TLS cases matched QEMU, C99 and both saved ZX paths; {len(BAD)} rejections')


if __name__ == '__main__':
    with TemporaryDirectory(prefix='arm32-tls-') as folder:
        suite(Path(folder))
