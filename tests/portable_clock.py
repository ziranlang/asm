"""Check Linux clock_gettime via Voyager, native C99 and saved ZX images."""
import argparse
from pathlib import Path
import struct
import tempfile
import time

from nasm_link import SDK, check, run
from nasm_voyager_linux import build_api, lower

TIMING = '''%include "syscall.inc"
global main
section .bss
outbuf: resb 65
section .text
main:
    call sys_now_us
    mov [rel outbuf+1], rax
    call sys_now_unix_sec
    mov [rel outbuf+9], rax
    mov edi, CLOCK_MONOTONIC
    lea rsi, [rel outbuf+17]
    mov eax, SYS_clock_gettime
    syscall
    test rax, rax
    jnz error
    mov edi, CLOCK_REALTIME
    lea rsi, [rel outbuf+33]
    mov eax, SYS_clock_gettime
    syscall
    test rax, rax
    jnz error
    mov edi, CLOCK_MONOTONIC
    lea rsi, [rel outbuf+49]
    mov eax, SYS_clock_gettime
    syscall
    test rax, rax
    jnz error
    mov eax, SYS_write
    mov edi, 1
    lea rsi, [rel outbuf+1]
    mov edx, 64
    syscall
    xor eax, eax
    ret
error:
    mov eax, 1
    ret
'''


def invalid():
    # Every valid part of these spans starts filled with a sentinel. The first
    # word fits even on the two overrun cases, so separate stores would corrupt it.
    text = '''global main
section .rodata
fixed: times 16 db 90
section .data
buf: times 16 db 90
section .text
main:
    sub rsp, 16
    mov r8, 0x5a5a5a5a5a5a5a5a
    mov [rsp], r8
    mov [rsp+8], r8
'''
    for clock, address, error in [(2, 'lea rsi,[rel buf]', 22), (-1, 'mov rsi,0', 22),
                                  (0, 'xor esi,esi', 14), (1, 'mov rsi,-1', 14),
                                  (1, 'mov rsi,0x100000008', 14), (0, 'lea rsi,[rel fixed]', 14),
                                  (1, 'lea rsi,[rel buf+1]', 14), (0, 'lea rsi,[rsp+1]', 14)]:
        text += f'''    mov eax, 228
    mov edi, {clock}
    {address}
    syscall
    cmp rax, -{error}
    jne error
'''
    for addr in ['rel buf', 'rel fixed', 'rsp']:
        for off in ['', '+8']:
            text += f'    cmp [{addr}{off}],r8\n    jne error\n'
    return text + '''    xor eax,eax
    add rsp,16
    ret
error:
    mov eax,1
    add rsp,16
    ret
'''


def program(api, root, work, text):
    source = work / 'clock.c'
    error = lower(api, root, {'clock.asm': text.encode()}, source)
    assert not error, error
    native, image = work / 'native', work / 'clock.zx'
    check('cc', '-std=c99', '-D_POSIX_C_SOURCE=200809L', '-O2', source, '-o', native)
    check(SDK / 'build/ziran-compile', 'build', source, '--target', 'zx', '-o', image)
    check(SDK / 'spec/zx-spec/build/zx01-check', image)
    return [[native], [SDK / 'build/ziran-run', image]]


def main(root, work):
    api = build_api(work)
    sysasm = (root / 'src/sys.asm').read_text()
    text = TIMING + sysasm[sysasm.index('\nsys_now_us:'):sysasm.index('\nsys_get_rss_kb:')]
    asm, obj, ref = work / 'clock.asm', work / 'clock.o', work / 'reference'
    asm.write_text(text)
    check('nasm', '-felf64', '-I' + str(root / 'include') + '/', asm, '-o', obj)
    check('cc', '-no-pie', '-Wl,-z,noexecstack', obj, '-o', ref)
    for command in [[ref], *program(api, root, work, text)]:
        m0, t0 = time.monotonic_ns(), time.time_ns()
        result = run(*command)
        t1, m1 = time.time_ns(), time.monotonic_ns()
        assert not result.returncode and not result.stderr, result
        us, unix, sec, ns, wall, sub, end, frac = struct.unpack('<8q', result.stdout)
        assert all(0 <= n < 10**9 for n in (ns, sub, frac))
        assert m0 // 1000 <= us <= (sec * 10**9 + ns) // 1000
        assert sec * 10**9 + ns <= end * 10**9 + frac <= m1
        assert t0 // 10**9 <= unix <= wall and t0 <= wall * 10**9 + sub <= t1
        print(command[0].name, 'Voyager clocks within host bounds')
    for command in program(api, root, work, invalid()):
        result = run(*command)
        assert (result.returncode, result.stdout, result.stderr) == (0, b'', b''), result
        print(command[0].name, 'rejected clock IDs and invalid spans without partial writes')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('voyager', type=Path, nargs='?', default=SDK.parents[1] / 'kryon/voyager')
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='portable-clock-') as folder:
        main(args.voyager.resolve(), Path(folder))
