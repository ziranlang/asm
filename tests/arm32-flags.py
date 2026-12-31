"""Compare every condition and all result bytes on QEMU and saved ZX.

Run with python3 -B modules/asm/tests/arm32-flags.py from the SDK root.
"""
from pathlib import Path
from subprocess import run
from tempfile import TemporaryDirectory

from arm32 import START, compare

MIN, MAX, MASK = 0x80000000, 0x7fffffff, 0xffffffff
CONDITIONS = ('eq', 'ne', 'cs', 'cc', 'mi', 'pl', 'vs', 'vc',
              'hi', 'ls', 'ge', 'lt', 'gt', 'le', 'hs', 'lo')


def vectors():
    for left, right in ((0, 0), (0, 1), (1, 0), (0, MASK), (MASK, 0),
                        (MIN, MIN), (MIN, MAX), (MAX, MIN), (MIN, 1), (MAX, MASK)):
        yield 'cmp r1,r2', left, right, 0
    for op in ('adds', 'cmn', 'subs', 'rsbs'):
        for left, right in ((MAX, 1), (MIN, MIN), (MASK, 1), (0, 1), (MIN, 1)):
            args = 'r1,r2' if op == 'cmn' else 'r6,r1,r2'
            yield f'{op} {args}', left, right, 0
    for carry in (0, 1):
        for op in ('adcs', 'sbcs'):
            for left, right in ((MAX, 0), (MIN, 0), (MASK, 0), (0, MASK), (0, 0)):
                yield f'{op} r6,r1,r2', left, right, carry
        for op in ('lsls', 'lsrs', 'asrs', 'rors'):
            for amount in (0, 31, 32, 33, 256):
                yield f'{op} r6,r1,r2', MIN | 1, amount, carry
        yield 'rrxs r6,r1', 1, 0, carry
        yield 'tst r1,r2,lsl #1', MIN, MAX, carry
        yield 'teq r1,r2,lsr #1', MAX, MASK, carry


def sequence(instruction, left, right, carry):
    # Seed V=1 with either carry state. All branch probes preserve NZCV.
    lines = ['push {r4,r5,r6,lr}', 'mov r4,#0', 'mov r5,#0', 'mov r6,#0',
             f'ldr r1,={left:#x}', f'ldr r2,={right:#x}',
             f'ldr r3,={MIN if carry else MAX:#x}', 'cmn r3,r3', instruction]
    for bit, condition in enumerate(CONDITIONS):
        reg = 'r4' if bit < 8 else 'r5'
        lines.extend([f'b{condition} 1f', 'b 2f',
                      f'1: orr {reg},{reg},#{1 << (bit % 8)}', '2:'])
    # Compare two condition masks and the complete 32-bit result, avoiding
    # collisions from truncating a result or checksum to the exit status.
    for operand in ('r4', 'r5', 'r6', 'r6,lsr #8', 'r6,lsr #16', 'r6,lsr #24'):
        lines.extend([f'mov r0,{operand}', 'bl putchar'])
    lines.extend(['mov r0,#0', 'pop {r4,r5,r6,pc}', '.ltorg'])
    return '; '.join(lines)


def main():
    if not __debug__:
        raise RuntimeError('The shared ARM comparison requires Python assertions')
    total = 0
    with TemporaryDirectory(prefix='arm32-flags-') as folder:
        tmp = Path(folder)
        run(['clang-19', '--target=armv7-linux-gnueabi', '-x', 'assembler',
             '-c', '-', '-o', tmp / 'start.o'], input=START, check=True)
        for mode in ('arm', 'thumb'):
            for instruction, left, right, carry in vectors():
                name = f'{instruction.split()[0]}-{left:08x}-{right:08x}-c{carry}'
                compare(tmp, name, mode, sequence(instruction, left, right, carry))
                total += 1
    print(f'{total} ARMv7/Thumb-2 saved images matched QEMU across 16 conditions')


if __name__ == '__main__':
    main()
