"""Check Linux private file mappings against the generated C and saved ZX."""
from pathlib import Path
import resource
import signal
import tempfile

from nasm_link import SDK, check, run
from nasm_voyager_linux import build_api, lower
from portable_files import call


def mapping(fd, size, access, offset, error=None):
    args = f'mov r10d,2\nmov r8,{fd}\nmov r9,{offset}\n'
    if error is not None:
        return args + call(9, 0, size, access, error)
    return (args + f'mov eax,9\nxor edi,edi\nmov rsi,{size}\nmov edx,{access}\n'
            'syscall\ncmp rax,-4096\njae failed\n')


def fixture(checked, fault=''):
    code = '''bits 64
global main
section .rodata
path: db "input",0
other: db "other",0
section .text
main:
push r12
push r13
'''
    code += call(257, -100, '@path', 0, 3)
    code += mapping(3, 0, 1, 0, -22) + mapping(3, 1, 1, 1, -22)
    code += mapping(65, 1, 1, 0, -9)
    code += call(257, -100, '@other', 1, 4) + mapping(4, 1, 1, 0, -13)
    code += call(3, 4, 0, 0, 0)
    if checked:
        code += mapping(3, 1, 4, 0, -22) + mapping(3, 1, 1, 1 << 53, -75)
    code += call(8, 3, 127, 0, 127)
    code += mapping(3, 16384, 1, 0) + 'mov r12,rax\n'
    code += mapping(3, 4097, 3, 4096) + 'mov r13,rax\n'
    code += call(8, 3, 0, 1, 127) + call(3, 3, 0, 0, 0)
    # Reuse the descriptor before the first page fault. Both mappings must
    # retain the first file, even after one is partially unmapped.
    code += call(257, -100, '@other', 0, 3)
    code += fault
    code += 'mov byte [r13+4095],33\nmov byte [r13+4096],44\n'
    code += call(1, 1, 'r13', 4103, 4103)
    code += call(11, 'r13', 4097, 0, 0)
    code += 'lea rdi,[r12+4096]\n' + call(11, 'rdi', 4096, 0, 0)
    code += call(1, 1, 'r12', 4096, 4096)
    code += 'lea rsi,[r12+8192]\n' + call(1, 1, 'rsi', 4096, 4096)
    code += call(11, 'r12', 16384, 0, 0) + call(3, 3, 0, 0, 0)
    return code + 'xor eax,eax\njmp done\nfailed: mov eax,1\ndone: pop r13\npop r12\nret\n'


def main(work):
    data = bytes((i * 13 + i // 4096) % 251 for i in range(8199))
    path = work / 'input'
    path.write_bytes(data)
    (work / 'other').write_bytes(b'not the mapped file')
    expected = data[4096:8191] + b'!,' + data[8193:] + data[:4096] + data[8192:] + bytes(4089)
    asm, obj, ref = work / 'map.asm', work / 'map.o', work / 'reference'
    asm.write_text(fixture(False))
    check('nasm', '-felf64', asm, '-o', obj)
    check('cc', '-no-pie', '-Wl,-z,noexecstack', obj, '-o', ref)
    result = run(ref, cwd=work)
    assert not result.returncode and result.stdout == expected and path.read_bytes() == data, result.returncode
    api = build_api(work)
    root = SDK.parents[1] / 'kryon/voyager'
    source, native, image = work / 'map.c', work / 'native', work / 'map.zx'
    for fault in ('', 'mov byte [r12],1\n', 'mov al,[r12+12288]\n'):
        error = lower(api, root, {'map.asm': fixture(True, fault).encode()}, source)
        assert not error, error
        check('cc', '-std=c99', '-O2', source, '-lm', '-o', native)
        check(SDK / 'build/ziran-compile', 'build', source, '--target', 'zx', '-o', image)
        check(SDK / 'spec/zx-spec/build/zx01-check', image)
        source.unlink()
        for cmd in ((native,), (SDK / 'build/ziran-run', image)):
            result = run(*cmd, cwd=work)
            assert result.returncode == (-signal.SIGABRT if fault else 0), (cmd, result.returncode, result.stderr[:300])
            assert result.stdout == (b'' if fault else expected) and path.read_bytes() == data
    print('PASS Linux, C99 and saved ZX private mappings, closed descriptors, page tails, offsets and two traps')


if __name__ == '__main__':
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    with tempfile.TemporaryDirectory(prefix='asm-file-map-') as folder:
        main(Path(folder))
