"""Compare GNU x86-64, host C99 and saved ZX, including divide faults."""
from pathlib import Path
import random
import resource
import signal
import tempfile

from portable import COMPILER, READER, RUNNER, run

ASM = Path(__file__).resolve().parents[1]
MASK = (1 << 64) - 1


def checked(*args, **kwargs):
    result = run(*args, **kwargs)
    assert not result.returncode, (args, result.stderr[:1500])
    return result.stdout


def compare(tmp, name, cases, fault=False):
    # Save both registers and the two defined flags before calling libc.
    # The stack stays aligned across calls and no caller-saved value is live.
    lines = ['.text', '.globl main', 'main:', 'push %r12']
    for a, d, c, op in cases:
        lines.extend([f'mov ${a & MASK:#x},%rax', f'mov ${d & MASK:#x},%rdx',
                      f'mov ${c & MASK:#x},%rcx', 'stc', op])
        if fault:
            continue
        if op.startswith('idiv'):
            lines.append('xor %ecx,%ecx')
        else:
            lines.extend(['setc %cl', 'seto %ch' if 'mul' in op else 'mov $0,%ch'])
        lines.extend(['push %rax', 'push %rdx', 'shl $1,%ch', 'or %ch,%cl', 'movzwl %cx,%edi', 'call putchar',
                      'pop %rdx', 'pop %rax'])
        # Serialize all 16 result bytes, including preserved upper bits.
        for reg in ('rax', 'rdx'):
            lines.extend(['push %rax', 'push %rdx', f'mov %{reg},%rdi'])
            lines.extend(['mov $8,%r12d', '1:', 'push %rdi', 'push %rdi', 'call putchar',
                          'pop %rdi', 'pop %rdi', 'shr $8,%rdi', 'dec %r12d', 'jnz 1b'])
            lines.extend(['pop %rdx', 'pop %rax'])
    lines.extend(['pop %r12', 'xor %eax,%eax', 'ret'])
    source = ('\n'.join(lines) + '\n').encode()
    native, host = tmp / 'native', tmp / 'host'
    c, image = tmp / 'integer.c', tmp / 'integer.zx'
    checked('cc', '-x', 'assembler', '-', '-Wl,-z,noexecstack', '-o', native, input=source)
    c.write_bytes(checked(tmp / 'lower', input=source))
    checked('cc', '-std=c99', '-O1', '-fsanitize=undefined', '-fno-sanitize-recover=all',
            c, '-o', host)
    checked(COMPILER, 'build', c, '--target', 'zx', '-o', image)
    checked(READER, image)
    ref, emitted, zx = run(native), run(host), run(RUNNER, image)
    if fault:
        assert ref.returncode == -signal.SIGFPE, (name, ref)
        assert emitted.returncode == -signal.SIGABRT, (name, emitted)
        assert zx.returncode != 0, (name, zx)
    else:
        assert ref.returncode == 0 and len(ref.stdout) == 17 * len(cases), (name, ref)
        for result in (emitted, zx):
            assert (result.returncode, result.stdout, result.stderr) == (0, ref.stdout, b''), (
                name, result.args, result.stderr[:500], ref.stdout.hex(), result.stdout.hex())


def main():
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    rng = random.Random(142)
    with tempfile.TemporaryDirectory(prefix='asm-integer-') as directory:
        tmp = Path(directory)
        checked('cc', '-std=c99', ASM / 'tests/portable_integer.c', ASM / 'ziran_asm.c',
                ASM / '../elf/ziran_elf.c', '-lm', '-o', tmp / 'lower')
        for op in ('cbw', 'cwde', 'cdqe', 'cwd', 'cdq', 'cqo',
                   'cbtw', 'cwtl', 'cltq', 'cwtd', 'cltd', 'cqto'):
            compare(tmp, op, [(a, 0x123456789abcdef0, 0, op) for a in
                              (0xfedcba9880008080, 0x123456787fff7f7f)])
        for w, reg, acc in [(8, 'cl', 'al'), (16, 'cx', 'ax'), (32, 'ecx', 'eax'), (64, 'rcx', 'rax')]:
            half = 1 << (w - 1)
            mask = 2 * half - 1
            for op in ('mul', 'imul'):
                pairs = [(0, -1), (-1, -1), (half, -1), (half, 1), (half - 1, 2),
                         (half, half), (-7, 9), (mask, mask)]
                pairs += [(rng.getrandbits(64), rng.getrandbits(64)) for _ in range(8)]
                for i in range(0, len(pairs), 4):
                    compare(tmp, (op, w, i), [(x, -1, y, f'{op} %{reg}')
                                               for x, y in pairs[i:i + 4]])
                compare(tmp, (op, w, 'alias'), [(-19, -3, 0, f'{op} %{acc}'),
                        (-19, -3, 0, f'{op} %' + {8:'ah',16:'dx',32:'edx',64:'rdx'}[w])])

            def div(x, y):
                a = (x & (mask if w != 8 else 65535)) | ((-1 << max(w, 16)) & MASK)
                return a, x >> w, y, f'idiv %{reg}'

            for i, group in enumerate([[(97, 7), (-97, 7), (97, -7), (-97, -7)],
                                       [(-half, 1), (half, -1), (-half, -half), (0, -1)],
                                       [(half * (half - 1) + 1, -half), (half * half, -half),
                                        (-half * (half - 1) - 1, -half), (-1, -half)]]):
                compare(tmp, ('idiv', w, i), [div(x, y) for x, y in group])
            compare(tmp, ('idiv', w, 'alias'), [(17, 0, 0, f'idiv %{acc}')])
            for x, y in [(1, 0), (-half, -1), (-half - 1, 1), (-2 * half * half, -half)]:
                compare(tmp, ('fault', w, x, y), [div(x, y)], True)
    print('GNU, C99 and ZX integer results, flags and divide traps agree')


if __name__ == '__main__':
    main()
