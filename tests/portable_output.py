"""Exercise guest export and atomic state writes in private directories."""
from pathlib import Path
import tempfile

from nasm_link import SDK, check, run
from nasm_voyager_linux import build_api, lower
from portable_files import call


def fixture(checked):
    code = ['''global main
section .rodata
folder: db "state",0
path: db "state/tmp",0
final: db "state/data",0
old: db "old",0
scratch: db "empty",0
; Reject legacy rename, mkdir, rmdir and unlink as in the Voyager sandbox.
; File metadata must also use stat/fstat. libc may replace either by
; newfstatat, which Voyager does not allow.
filter:
    dw 32
    db 0,0
    dd 0
    dw 21
    db 4,0
    dd 262
    dw 21
    db 3,0
    dd 82
    dw 21
    db 2,0
    dd 83
    dw 21
    db 1,0
    dd 84
    dw 21
    db 0,1
    dd 87
    dw 6
    db 0,0
    dd 0x0005000d
    dw 6
    db 0,0
    dd 0x7fff0000
payload: db 65,0,255,66
section .bss
buf: resb 6
info: resb 144
program: resq 2
section .text
main:
push rbx
xor r8d,r8d
mov word [rel program],8
lea rax,[rel filter]
mov [rel program+8],rax
''']

    def op(nr, fd, p, n, expected, offset=0):
        setup = f'lea r10,[rel {offset}]' if isinstance(offset, str) else f'mov r10,{offset}'
        code.append(f'mov ebx,{len(code)}\n{setup}\n' + call(nr, fd, p, n, expected))

    op(157, 38, 1, 0, 0)
    op(317, 1, 0, '@program', 0)
    op(258, -100, '@scratch', 448, 0)
    op(263, -100, '@scratch', 512, 0)
    op(263, -100, '@scratch', 512, -2)
    op(263, -100, '@old', 512, -20)
    op(258, -100, '@folder', 511, 0)
    op(257, -100, '@path', 193, 3, 438)
    op(257, -100, '@path', 193, -17, 438)
    op(257, -100, '@path', 0, 4)
    op(4, '@path', '@info', 0, 0)
    op(5, 4, '@info', 0, 0)
    op(77, 4, 0, 0, -22)
    op(77, 3, -1, 0, -22)
    if checked:
        op(77, 3, 9007199254740992, 0, -75)
        op(77, 1, 0, 0, -9)
    op(0, 3, '@buf', 1, -9)
    op(1, 4, '@payload', 1, -9)
    if checked:
        op(1, 3, '@payload', 5, -14)
        op(1, 3, '@payload', 4294967297, -14)
        op(18, 3, -1, 1, -14)
        op(17, 4, '@payload', 1, -14)
        op(257, -100, '@payload+3', 577, -14, 438)
    op(8, 3, 0, 1, 0)
    op(1, 3, '@payload', 4, 4)
    op(18, 3, '@payload+3', 1, 1, 0)
    op(18, 3, '@payload', 1, -22, -1)
    op(8, 3, 0, 1, 4)
    op(17, 4, '@buf', 4, 3, 1)
    op(1, 1, '@buf', 3, 3)
    op(8, 4, 0, 1, 0)
    op(74, 3, 0, 0, 0)
    op(3, 3, 0, 0, 0)
    op(1, 3, '@payload', 1, -9)
    op(77, 3, 0, 0, -9)
    op(257, -100, '@path', 1026, 3)
    op(8, 3, 1, 0, 1)
    op(1, 3, '@payload', 2, 2)
    op(8, 3, 0, 1, 6)
    # A second appender and a positioned append leave our cursor alone.
    op(257, -100, '@path', 1025, 5)
    op(1, 5, '@payload', 2, 2)
    op(18, 3, '@payload', 1, 1, 0)
    op(8, 5, 0, 1, 8)
    op(8, 3, 0, 1, 6)
    op(8, 4, 0, 2, 9)
    op(77, 5, 5, 0, 0)
    op(8, 3, 0, 1, 6)
    op(8, 5, 0, 1, 8)
    op(8, 4, 0, 2, 5)
    op(77, 3, 6, 0, 0)
    op(3, 5, 0, 0, 0)
    op(8, 3, 0, 0, 0)
    op(0, 3, '@buf', 6, 6)
    op(1, 1, '@buf', 6, 6)
    op(3, 3, 0, 0, 0)
    op(3, 4, 0, 0, 0)
    if checked:
        op(264, -100, '@path', -100, -14, -1)
    op(264, -100, '@path', -100, 0, 'final')
    op(257, -100, '@old', 577, 3, 384)
    op(8, 3, 0, 2, 0)
    op(3, 3, 0, 0, 0)
    op(263, -100, '@folder', 512, -39)
    op(263, -100, '@old', 0, 0)
    return ''.join(code) + 'xor ebx,ebx\nfailed: mov eax,ebx\npop rbx\nret\n'


def verify(work, *cmd):
    folder = work / cmd[0].name
    folder.mkdir()
    (folder / 'old').write_bytes(b'truncate me')
    result = run(*cmd, cwd=folder, umask=0o027)
    assert not result.returncode and not result.stderr, (cmd, result.returncode, result.stderr[:500])
    path = folder / 'state/data'
    assert path.read_bytes() == b'B\0\xffBA\0' and result.stdout == b'\0\xffB' + path.read_bytes()
    assert path.stat().st_mode & 511 == 0o640 and path.parent.stat().st_mode & 511 == 0o750
    assert not (folder / 'old').exists() and not (folder / 'state/tmp').exists()
    print(cmd[0].name, 'file writes, offsets, permissions and atomic save passed')


def main(work):
    asm, obj, ref = work / 'output.asm', work / 'output.o', work / 'reference'
    asm.write_text(fixture(False))
    check('nasm', '-felf64', asm, '-o', obj)
    check('cc', '-no-pie', '-Wl,-z,noexecstack', obj, '-o', ref)
    source, native, image = work / 'output.c', work / 'native', work / 'output.zx'
    root = SDK.parents[1] / 'kryon/voyager'
    error = lower(build_api(work), root, {'output.asm': fixture(True).encode()}, source)
    assert not error, error
    check('cc', '-std=c99', '-D_POSIX_C_SOURCE=200809L', '-O2', source, '-o', native)
    check(SDK / 'build/ziran-compile', 'build', source, '--target', 'zx', '-o', image)
    check(SDK / 'spec/zx-spec/build/zx01-check', image)
    outputs = work / 'results'
    outputs.mkdir()
    verify(outputs, ref)
    verify(outputs, native)
    verify(outputs, SDK / 'build/ziran-run', image)


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='portable-output-') as folder:
        main(Path(folder))
