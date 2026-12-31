"""Differential NASM integer tests. Run python3 -B tests/nasm_numbers.py.

Supply --voyager PATH to exercise the file-mode instructions used by Voyager
before Linux sys_openat calls.
"""
import argparse
from pathlib import Path
import re
import struct
import sys
import tempfile
import unittest

from nasm_link import compare, run
from nasm_voyager_linux import build_api, linux_sources, lower


class Numbers(unittest.TestCase):
    voyager = None

    @classmethod
    def setUpClass(cls):
        folder = tempfile.TemporaryDirectory(prefix='nasm-numbers-')
        cls.addClassCleanup(folder.cleanup)
        cls.work = Path(folder.name)
        cls.api = build_api(cls.work)

    def test_file_mode(self):
        modes = {'suffix': 'mov ecx, 0644o', 'prefix': 'mov ecx, 0o644'}
        if self.voyager:
            pattern = re.compile(r'(?m)^[ \t]*(mov[ \t]+ecx,[ \t]*(0644o|0o644))\s+call\s+sys_openat\b')
            modes = {path: match[1] for path in linux_sources(self.voyager)
                     for match in pattern.finditer((self.voyager / path).read_text())}
            self.assertIn('src/main.asm', modes)
            self.assertEqual({line.split()[-1] for line in modes.values()}, {'0644o', '0o644'})
        for source, instruction in modes.items():
            with self.subTest(source=source):
                compare(self.api, self.work, source, [f'''global main
main:
    {instruction}
    cmp ecx, 420
    sete al
    movzx eax, al
    ret
'''], 1)

    def test_radices(self):
        # Generate independent expected values from NASM's raw data bytes.
        # Compare all 64 bits, including bits that cannot affect an exit code.
        for family, tokens in {
            'bare decimal': '0644 0000',
            'leading zeros': '08 000019',
            'binary': '0b101 0Y110 101b 0101Y 0B 0y',
            'octal': '0644o 0o644 0Q644 644Q 17O 0q',
            'decimal': '0d123 0T123 011d 012T 0D',
            'hex': '0x1f 0H1F 0ffh 10X $0ff 0X 0deadbeefh 0xffffffffffffffff',
            'ambiguous digits': '0badh 0d10h 0x10b 0b101H 0e1h 0x0d',
            'separators': '1_000 1__2 1_ 0x_1 10_h 0b1111_0000 1_2Q 0xFFFF_FFFF_FFFF_FFFF',
            'overflow': '18446744073709551616 0x1_0000_0000_0000_002a',
            'expressions': '-10q (0b11+0d5) (7o<<4) (0FFh&1010b)',
        }.items():
            with self.subTest(family=family):
                asm, binary = self.work / 'values.asm', self.work / 'values.bin'
                values = tokens.split()
                asm.write_text('dq ' + ', '.join(values) + '\n')
                result = run('nasm', '-fbin', asm, '-o', binary)
                self.assertEqual(result.returncode, 0, result.stderr)
                expected = struct.unpack(f'<{len(values)}Q', binary.read_bytes())
                body = ['global main', 'main:']
                for token, value in zip(values, expected):
                    body.extend([f'mov rax, {token}', f'mov rcx, {value:#x}',
                                 'cmp rax, rcx', 'jne .bad'])
                body.extend(['mov eax, 1', 'ret', '.bad: xor eax, eax', 'ret'])
                compare(self.api, self.work, family, ['\n'.join(body) + '\n'], 1)

    def test_directives(self):
        compare(self.api, self.work, 'preprocessor, equ, storage and addresses', ['''
%define MASK 0_17q
%assign DISPLACEMENT 0b1_00
%if MASK == 0xF && DISPLACEMENT == 04d
section .data
size_bytes equ 0t10 - 6o
items: times 10b dd 0_FFh
section .text
global main
main:
    lea rdx, [rel items]
    mov eax, [rdx + DISPLACEMENT]
    and eax, MASK
    add eax, size_bytes
    ret
%else
%error numeric condition failed
%endif
'''], 19)

    def test_invalid(self):
        for token in '08o 0q9 0b2 102B 2y 0y2 0x1g 0z1 123abc 0x10h 0b1b 0o7q 0d10d 0b10o 0x1.2'.split():
            with self.subTest(token=token):
                text = f'global main\nmain: mov eax, {token}\nret\n'.encode()
                src = self.work / 'invalid.asm'
                src.write_bytes(text)
                native = run('nasm', '-felf64', src, '-o', self.work / 'invalid.o')
                self.assertEqual(native.returncode, 1, native.stderr)
                self.assertIn(b'error:', native.stderr)
                error = lower(self.api, self.work, {src.name: text})
                self.assertTrue(error.startswith('source 1 (invalid.asm):'), error)


if __name__ == '__main__':
    if not __debug__:
        raise RuntimeError('NASM comparisons require Python assertions')
    parser = argparse.ArgumentParser(add_help=False)
    parser.add_argument('--voyager', type=Path)
    options, remaining = parser.parse_known_args()
    Numbers.voyager = options.voyager
    unittest.main(argv=[sys.argv[0], *remaining])
