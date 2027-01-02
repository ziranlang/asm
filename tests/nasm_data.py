"""Run from modules/asm with python3 tests/nasm_data.py [path/to/kryon/voyager]."""
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[1]
source = rb'''
section .rodata
global greeting
greeting: db 'a,;b', 10, "c\d", 0
length equ $ - greeting
words dw 'abc', 0xdead, -2
align 16
floats: dd 1.0, -0.25, 1.0e9
        dq -0.0, 0.5, 1e-3, 1.25E+2
        dq 0644, 0644o, 0o644, $0ff, 0xfeed, 0DEADh, 0e1h, 0xffff_ffff_ffff_ffff
        db '0644o', 0_7q, 0b10, 08
        db `\x41a\t\n`, `\u00e9\U0001f600`, `\a\v\e\0`, '\', "\u00"
        dd 'GIF8' + 1, ('a' - 10)
        dw `\x00\x01\x02`
section .data
    dd later - first, first - later
first: db 1, 2, 3
later:
values: times 3 dw length, 0x1234
        dd (($ - values) / 4)
        dq 0xFEDCBA9876543210
section .bss
global arena
arena resb length
alignb 16
.local: resw 3
resd 2
resq 4
end_space:
space: EQU end_space - arena
section .rodata
    dd space, length, $ - $$
section .data
    times 2 dq greeting+1
section .text
global main
main: mov eax, length
ret
'''


def sections(data):
    start, = struct.unpack_from('<Q', data, 40)
    stride, count, names = struct.unpack_from('<HHH', data, 58)
    headers = [struct.unpack_from('<IIQQQQIIQQ', data, start + i * stride)
               for i in range(count)]
    table = headers[names][4]
    result = {}
    for offset, kind, flags, _, pos, size, _, _, align, _ in headers:
        name = data[table+offset:data.index(b'\0', table+offset)].decode()
        if name in ('.rodata', '.data', '.bss', '.text') and size:
            result[name] = (kind, flags, size, align, data[pos:pos+size] if kind != 8 else None)
    return result


def build(name, work):
    exe = work / name
    args = ['cc', '-std=c99', '-Wall', '-Wextra', '-Werror', '-pedantic', f'tests/{name}.c']
    if name == 'nasm_data':
        args += ['../elf/ziran_elf.c', '-lm']
    subprocess.run([*args, '-o', exe], cwd=root, check=True)
    return exe


def assemble(exe, text):
    result = subprocess.run([exe], input=text, capture_output=True)
    assert result.returncode == 0, result.stderr
    return result.stdout


def reference(work, text):
    obj = work / 'reference.o'
    src = work / 'reference.asm'
    src.write_bytes(text)
    subprocess.run(['nasm', '-felf64', '-o', obj, src], check=True)
    return obj.read_bytes()


def voyager(path, work, exe):
    expand = build('nasm_expand', work)
    pattern = re.compile(rb'(?m)^\s*%include\s+"([^"]+)"[ \t]*(?:;.*)?$')

    def inline(file):
        def include(match):
            name = match[1].decode()
            target = path / name
            return inline(target if target.exists() else path / 'include' / name) + b'\n'
        return pattern.sub(include, file.read_bytes())

    files = sorted((path / 'src').rglob('*.asm'))
    assert path / 'src/main.asm' in files
    compared = 0
    mismatches = []
    for file in files:
        expanded = subprocess.run([expand, '-'], input=inline(file), stdout=subprocess.PIPE,
                                  check=True).stdout
        # Isolate declarations from unrelated unsupported code instructions.
        data = []
        active = False
        for line in expanded.splitlines():
            if line.startswith(b'section '):
                active = line.split()[1] in (b'.data', b'.rodata', b'.bss')
            if active:
                data.append(line)
        if not data:
            continue
        text = b'\n'.join(data) + b'\n'
        obj = assemble(exe, text)
        original = work / 'voyager.o'
        subprocess.run(['nasm', '-felf64', '-Iinclude/', file, '-o', original],
                       cwd=path, check=True, capture_output=True)
        expected = sections(original.read_bytes())
        expected.pop('.text', None)
        actual = sections(obj)
        for name in expected.keys() | actual.keys():
            if expected.get(name) != actual.get(name):
                lhs = expected.get(name, ())
                rhs = actual.get(name, ())
                offset = next((i for i, (a, b) in enumerate(zip(lhs[-1] or b'', rhs[-1] or b''))
                               if a != b), None) if lhs and rhs else None
                mismatches.append((file.name, name, lhs[:4], rhs[:4], offset))
        compared += 1
    assert not mismatches, mismatches[:15]
    print(f'Matched NASM data sections from {compared} of {len(files)} Voyager sources')


with tempfile.TemporaryDirectory(prefix='nasm-data-') as tmp:
    work = Path(tmp)
    exe = build('nasm_data', work)
    obj = assemble(exe, source)
    expected = sections(reference(work, source))
    actual = sections(obj)
    assert actual == expected, (actual, expected)
    long_name = b'v' * 65
    constants = (b'section .data\nv equ 11\nV equ 13\n' + long_name + b' equ 17\n'
                 b'anchor:\n.local equ 19\ndd v, V, ' + long_name + b', .local, anchor.local\n'
                 b'end_label:\ndd end_label - anchor, $ - $$\n')
    assert sections(assemble(exe, constants)) == sections(reference(work, constants))
    for count in (255, 256, 257):
        row = b','.join(f'0x{i % 256:02X}'.encode() for i in range(count))
        data = (b'section .data\nbytes: db ' + row + b'\n'
                b'db 0, 255, 0b11, 0ffh, 0_7q\ndb 1, 2, 3+4, "abc", -1\n')
        assert sections(assemble(exe, data)) == sections(reference(work, data)), count
    output = work / 'actual.o'
    output.write_bytes(obj)
    relocs = subprocess.check_output(['readelf', '-rW', output])
    assert relocs.count(b'R_X86_64_64') == 2 and relocs.count(b'greeting + 1') == 2, relocs
    imports = b'extern alpha:weak, beta, gamma:weak\nsection .data\ndq alpha, beta, gamma\n'
    output.write_bytes(assemble(exe, imports))
    reference(work, imports)
    for path in (output, work / 'reference.o'):
        symbols = subprocess.check_output(['readelf', '-Ws', path]).splitlines()
        bindings = {row.split()[-1]: row.split()[4] for row in symbols
                    if len(row.split()) == 8 and row.split()[6] == b'UND'}
        assert bindings == {b'alpha': b'WEAK', b'beta': b'GLOBAL', b'gamma': b'WEAK'}, bindings
    for invalid in (b'dd 08o', b'dq 0x10h', b'times 2y db 0',
                    b'resb -1', b'resq 999999999', b'db 1,', b'dw 1,,3', b'bad equ $ - missing',
                    b'dd x - y', b'align 3', b'foo: db 1\nfoo: db 2', b'section .bss\ndd 1'):
        result = subprocess.run([exe], input=b'section .data\n' + invalid, capture_output=True)
        assert result.returncode == 1 and result.stderr and not result.stdout, invalid
    print('NASM section bytes, flags, alignment, reservations, relocations and failures verified')
    if len(sys.argv) > 1:
        voyager(Path(sys.argv[1]).resolve(), work, exe)
