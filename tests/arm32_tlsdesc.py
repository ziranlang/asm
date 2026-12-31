"""Compare GCC GNU2 TLSDESC relaxation with GNU as and static GNU ld."""
from os import environ
from pathlib import Path
from subprocess import run
from tempfile import TemporaryDirectory

from arm32_gcc_tls import MAIN, WORKER
from arm32_tls import HERE, SETUP, START
from arm32_units import verify_linked

PREFIX = environ.get('ARM_PREFIX', 'arm-linux-gnueabihf-')
GCC = environ.get('ARM_GCC', PREFIX + 'gcc')
PAIR = '.arm; main: ldr r0,pool; site: bl v(tlscall); bx lr; pool: .word v(tlsdesc) + (. - site + 0)'
DATA = '; .tdata; v: .word 7; w: .word 8'
BAD = [PAIR, '.weak v; ' + PAIR, PAIR + '; .data; v: .word 1',
       PAIR.split('; pool:')[0].replace('ldr r0,pool', 'mov r0,#0') + DATA,
       PAIR + '; .word v(tlsdesc) + (. - site + 0)' + DATA]
BAD += [PAIR.replace(old, new) + DATA for old, new in (
    ('v(tlscall)', 'w(tlscall)'), ('bl v(tlscall)', 'nop'), ('bl ', 'b '),
    ('+ 0', '+ 1'), ('.arm', '.thumb'), ('+ 0', '- 0'), ('site +', 'main +'),
    ('site +', 'missing +'), ('+ 0)', '+ 0) + 4'), ('pool:', '.data; pool:'),
    ('(tlsdesc)', '(tlsdesc_seq)'), ('(tlscall)', '(tlsdesc)'))]


def compile_unit(mode, src, opt):
    return run([GCC, '-march=armv7-a', '-mfloat-abi=soft', '-m' + mode, opt,
                '-ffreestanding', '-fPIC', '-mtls-dialect=gnu2', '-S', '-x', 'c', '-', '-o', '-'],
               input=src.encode(), check=True, stdout=-1).stdout


def assemble(path, text):
    run([PREFIX + 'as', '-march=armv7-a', '-o', path], input=text, check=True)


if __name__ == '__main__':
    with TemporaryDirectory(prefix='arm32-tlsdesc-') as folder:
        tmp = Path(folder)
        run(['cc', '-std=c99', '-Wall', '-Wextra', '-Werror', HERE / 'arm32.c',
             '-o', tmp / 'lower'], check=True)
        for text in BAD:
            bad = run([tmp / 'lower'], input=text.encode(), capture_output=True)
            assert bad.returncode == 1 and b'ARM line' in bad.stderr and not bad.stdout, text
        startup = START.replace(b'_start: bl main', b'_start:\n' + SETUP + b'    bl main')
        assemble(tmp / 'start.o', b'.syntax unified\n' + startup)
        count = 0
        for opt, model in [('-O2', 'global-dynamic'), ('-Os', 'global-dynamic'),
                           ('-O0', 'global-dynamic'), ('-O2', 'local-dynamic')]:
            for mode, other in [('arm', 'thumb'), ('thumb', 'arm')]:
                units = [compile_unit(mode, MAIN, opt),
                         compile_unit(other, WORKER.replace('MODEL', model), opt)]
                objs = [tmp / 'main.o', tmp / 'worker.o']
                for obj, text, isa in zip(objs, units, [mode, other]):
                    assemble(obj, text)
                    rel = run(['readelf', '-Wr', obj], check=True, stdout=-1).stdout
                    call = b'R_ARM_TLS_CALL' if isa == 'arm' else b'R_ARM_THM_TLS_CALL'
                    assert rel.count(call) == rel.count(b'R_ARM_TLS_GOTDESC') > 0, rel
                for order in (1, -1):
                    ref = tmp / 'native'
                    run([PREFIX + 'ld', '-static', tmp / 'start.o', *objs[::order], '-o', ref], check=True)
                    count += verify_linked(tmp, units[::order], [0, 1, 127, 128, 255], ref)
        # Relaxation must preserve LR (the leaf never saves it) and flags.
        for mode, bit in [('arm', 0), ('thumb', 1)]:
            leaf = f'''.syntax unified
.{mode}
.global main
.type main,%function
main:
    ldr r0,pool
    cmp r0,r0
site: bl v(tlscall)
    bne fail
    mrc p15,0,r1,c13,c0,3
    ldr r0,[r1,r0]
    bx lr
fail: mov r0,#1
    bx lr
.balign 4
pool: .word v(tlsdesc) + (. - site + {bit})
.section .tdata,"awT",%progbits
v: .word 73
'''.encode()
            assemble(tmp / 'leaf.o', leaf)
            ref = tmp / 'native'
            run([PREFIX + 'ld', '-static', tmp / 'start.o', tmp / 'leaf.o', '-o', ref], check=True)
            assert run(['qemu-arm', ref], timeout=5).returncode == 73
            count += verify_linked(tmp, [leaf], [0], ref)
        print(f'{count} GNU2 TLS cases matched QEMU, C99 and both saved ZX paths, {len(BAD)} rejections')
