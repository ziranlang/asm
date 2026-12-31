"""Check Linux getrandom with Voyager's wrapper on NASM, C99 and saved ZX."""
from pathlib import Path
import sys
import tempfile

from nasm_link import SDK, check, run
from nasm_voyager_linux import build_api, lower


# Keep random bytes in anonymous test buffers and don't print their contents.
def fixture(guest):
    text = '''bits 64
global main
extern sys_getrandom
section .rodata
fixed: times 16 db 90
section .data
buf: times 520 db 90
section .text
main:
    push rbx
    lea rbx, [rel buf+1]
'''
    cases = [('xor edi,edi', 0, 0, 0), ('xor edi,edi', 0, 8, -22),
             ('mov rdi,rbx', 12, 6, -22), ('mov rdi,rbx', 12, 0x80000000, -22),
             ('xor edi,edi', 1, 0, -14), ('lea rdi,[rel fixed]', 16, 0, -14)]
    if guest:
        cases += [('mov rdi,rbx', 520, 0, -14), ('mov rdi,rbx', 1 << 32, 0, -14),
                  ('mov rdi,-2', 8, 0, -14), ('lea rdi,[rel buf+519]', 2, 0, -14)]
    for pointer, count, flags, expected in cases:
        text += f'''    {pointer}
    mov rsi,{count}
    mov edx,{flags}
    call sys_getrandom
    cmp rax,{expected}
    jne error
'''
    text += '''    mov ecx,520
verify:
    cmp byte [rbx+rcx-2],90
    jne error
    dec ecx
    jnz verify
'''
    for start, count, flags in [(0, 2, 0), (2, 257, 1), (259, 256, 0), (515, 2, 3)]:
        text += f'''    lea rdi,[rbx+{start}]
    mov esi,{count}
    mov edx,{flags}
    call sys_getrandom
    cmp rax,{count}
    jne error
'''
    return text + '''    cmp byte [rbx-1],90
    jne error
    cmp word [rbx+517],0x5a5a
    jne error
    mov eax,1
    mov edi,1
    mov rsi,rbx
    mov edx,517
    syscall
    cmp rax,517
    jne error
    xor eax,eax
    pop rbx
    ret
error:
    mov eax,1
    pop rbx
    ret
'''


def verify(cmd):
    samples = []
    for _ in range(2):
        proc = run(*cmd)
        assert proc.returncode == 0 and not proc.stderr, (cmd[0], proc.returncode, proc.stderr[:240])
        assert len(proc.stdout) == 517
        samples.append(proc.stdout)
    for off in (2, 258, 482):
        left, right = (data[off:off + 32] for data in samples)
        assert left != right and left != b'Z' * 32 and right != b'Z' * 32
    print('PASS', cmd[0].name, 'Voyager getrandom, checked ranges, flags and fresh bytes')


def main(root, work):
    api = build_api(work)
    wrapper = root / 'src/sys.asm'
    asm, native = work / 'request.asm', work / 'reference'
    asm.write_text(fixture(False))
    objects = []
    for source in (asm, wrapper):
        obj = work / (source.stem + '.o')
        check('nasm', '-felf64', '-I' + str(root / 'include') + '/', source, '-o', obj)
        objects.append(obj)
    check('cc', '-no-pie', '-Wl,-z,noexecstack', *objects, '-o', native)
    verify([native])
    asm.write_text(fixture(True))
    c, host, image = work / 'sys.c', work / 'host', work / 'sys.zx'
    error = lower(api, root, {asm.name: asm.read_bytes(), 'src/sys.asm': wrapper.read_bytes()}, c)
    assert not error, error
    check('cc', '-std=c99', '-D_POSIX_C_SOURCE=200809L', '-O2', c, '-o', host)
    verify([host])
    check(SDK / 'build/ziran-compile', 'build', c, '--target', 'zx', '-o', image)
    check(SDK / 'spec/zx-spec/build/zx01-check', image)
    c.unlink()
    asm.unlink()
    verify([SDK / 'build/ziran-run', image])


if __name__ == '__main__':
    voyager = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else SDK.parents[1] / 'kryon/voyager'
    with tempfile.TemporaryDirectory(prefix='voyager-random-') as folder:
        main(voyager, Path(folder))
