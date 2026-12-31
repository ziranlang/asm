"""Standalone C99 token parser vs NASM. Run python3 -B tests/nasm_number_parser.py."""
import ctypes as C
from pathlib import Path
import subprocess
import tempfile
import unittest

MODULE = Path(__file__).resolve().parents[1]
INVALID, OK, OVERFLOW = range(3)
SENTINEL = 0x123456789ABCDEF0


class Parser(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        folder = tempfile.TemporaryDirectory(prefix='nasm-number-parser-')
        cls.addClassCleanup(folder.cleanup)
        cls.work = Path(folder.name)
        library = cls.work / 'numbers.so'
        subprocess.run(['cc', '-std=c99', '-Wall', '-Wextra', '-Werror', '-pedantic',
                        '-shared', '-fPIC', '-x', 'c', '-', '-o', library],
                       cwd=MODULE, check=True, timeout=30, input=b'''
#include "nasm_numbers.inc"
int parse(const char *s, size_t n, uint64_t *result) {
  return nasm_number(s, n, result);
}
''')
        cls.parse = C.CDLL(str(library)).parse
        cls.parse.argtypes = [C.c_char_p, C.c_size_t, C.POINTER(C.c_uint64)]
        cls.parse.restype = C.c_int

    def check_native(self, token, expected):
        # Force an imm64 so the entire value survives optimization. Unlike dq,
        # an integer instruction also rejects floating point tokens.
        src = self.work / 'literal.asm'
        binary = self.work / 'literal.bin'
        src.write_text(f'bits 64\nmov rax, strict qword {token}\n')
        native = subprocess.run(['nasm', '-fbin', '-w+number-overflow', src, '-o', binary],
                                capture_output=True, timeout=5)
        if expected == INVALID:
            self.assertEqual(native.returncode, 1, native.stderr)
            self.assertIn(b'error:', native.stderr)
            value = SENTINEL
        else:
            self.assertEqual(native.returncode, 0, native.stderr)
            self.assertEqual(b'number-overflow' in native.stderr, expected == OVERFLOW,
                             native.stderr)
            code = binary.read_bytes()
            self.assertEqual((len(code), code[:2]), (10, b'\x48\xb8'))
            value = int.from_bytes(code[2:], 'little')
        result = C.c_uint64(SENTINEL)
        status = self.parse(token.encode() + b',next', len(token), C.byref(result))
        self.assertEqual((status, result.value), (expected, value))

    def test_valid(self):
        tokens = '''0 0644 0644o 0o644 0Q644 644Q 17O 08 000019 0d123 0T123 011d 012T
                    0b101 0Y110 101b 0101Y 0x1f 0H1F 0ffh 10X $0ff $1b $0_ff
                    0badh 0d10h 0x10b 0b101H 0e1h 0x0d 0deadbeefh 0h1b 0b0x
                    1_000 1__2 1_ 0x_1 10_h 0b1111_0000 1_2Q 0xFFFF_FFFF_FFFF_FFFF
                    0x_ 0_b 0b_ 0__ 0xFF_ 0_1h 18446744073709551615'''.split()
        tokens.extend('0' + marker for marker in 'bByYoOqQdDtThHxX')
        for token in tokens:
            with self.subTest(token=token):
                self.check_native(token, OK)

    def test_invalid(self):
        for token in '''08o 0q9 0b2 102B 2y 0y2 0x1g 0z1 123abc 0x10h 0b1b 0o7q
                        0d10d 0b10o 0x1.2 0e10 0y1b 0o1h 0b1d 0_b1 1h_ 123d_
                        $ff $1h $0x1 0x10000000000000000g'''.split():
            with self.subTest(token=token):
                self.check_native(token, INVALID)

    def test_limits(self):
        for value in (2**64 - 1, 2**64, 2**64 + 1, 2**128 + 37):
            for token in (str(value), f'0x{value:x}', f'0{value:X}h', f'0q{value:o}',
                          f'{value:b}y', f'0b{value:_b}', f'$0{value:x}'):
                with self.subTest(token=token):
                    self.check_native(token, OVERFLOW if value >= 2**64 else OK)

    def test_token_boundary(self):
        for token in (b'', b'$', b'$$', b'-1', b'+1', b'1+2', b' 1', b'1 ', b'1\x002', b'_1'):
            with self.subTest(token=token):
                result = C.c_uint64(SENTINEL)
                self.assertEqual(self.parse(token, len(token), C.byref(result)), INVALID)
                self.assertEqual(result.value, SENTINEL)


if __name__ == '__main__':
    unittest.main()
