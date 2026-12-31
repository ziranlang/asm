"""Exercise Voyager double shifts against hardware, generated C99 and ZX."""
from pathlib import Path
import tempfile

from portable import run
from portable_integer import ASM, checked, compare


def main():
    with tempfile.TemporaryDirectory(prefix='asm-shift-') as folder:
        tmp = Path(folder)
        lower = tmp / 'lower'
        checked('cc', '-std=c99', '-Wall', '-Wextra', '-Werror', '-pedantic',
                ASM / 'tests/portable_integer.c', ASM / 'ziran_asm.c',
                ASM / '../elf/ziran_elf.c', '-lm', '-o', lower)
        for op in ('cpuid', 'xgetbv'):
            result = run(lower, input=f'main:\n{op}\nret\n'.encode())
            assert result.returncode == 1 and b'host CPU' in result.stderr, result
        a, d = 0x9234567880018081, 0x76543210ffee5555
        for op in ('shld', 'shrd'):
            for bits, dst, src in [(16, 'ax', 'dx'), (32, 'eax', 'edx'), (64, 'rax', 'rdx')]:
                cases = [(a, d, count, f'{op} %cl,%{src},%{dst}')
                         for count in (0, 1, bits - 1, bits)]
                compare(tmp, (op, bits, 'cl'), cases)
                # Capture defined OF/SF/ZF/PF in the source register after shifting.
                flags = '\nseto %dl\nsets %dh\nsetz %cl\nsetp %ch\nmov %cx,%ax'
                compare(tmp, (op, bits, 'immediate'), [
                    (a, d, 0, f'{op} $1,%{src},%{dst}' + flags),
                    (a, d, 0, f'{op} $2,%{src},%{dst}'),
                    (a, d, 0, f'{op} $1,%{dst},%{dst}'),
                    (a, d, 0, f'push %rax\n{op} $1,%{src},(%rsp)\npop %rax'),
                ])
        print('Double shifts match hardware in C99 and ZX')


if __name__ == '__main__':
    main()
