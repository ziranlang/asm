"""Focused ARM modified-immediate carry check, using the shared saved-ZX test."""
from pathlib import Path
from subprocess import run
from tempfile import TemporaryDirectory

from arm32 import HERE, START, compare

# 4 ROR 2 is 1. Unlike unrotated #1, the explicit rotation clears C.
BODY = 'mov r0,#0; cmp r0,r0; movs r1,#4,#2; bcs 1f; mov r0,#37; 1:'


# Instruction, incoming carry, low result byte, outgoing carry. r2 is zero.
CASES = (
    ('movs r1,#1,#0', 1, 1, 1),
    ('movs r1,#1,#0', 0, 1, 0),
    ('movs r1,#4,#2', 1, 1, 0),
    ('movs r1,#0,#2', 1, 0, 0),
    ('movs r1,#2,#2', 0, 0, 1),
    ('movs r1,#255,#30', 1, 252, 0),
    ('mvns r1,#2,#2', 0, 255, 1),
    ('ands r1,r2,#2,#2', 0, 0, 1),
    ('teq r2,#4,#2', 1, 0, 0),
    ('mov r1,#4,#2', 1, 1, 1),
    ('adcs r1,r2,#4,#2', 1, 2, 0),
    ('sbcs r1,r2,#2,#2', 0, 255, 0),
)
INVALID = (
    'movs r1,#256,#2', 'movs r1,#-1,#2', 'movs r1,#4,#-2',
    'movs r1,#4,#1', 'movs r1,#4,#31', 'movs r1,#4,#32',
    'movs r1,#4,r2', 'movs r1,r2,#2', 'movs r1,#4,#2,#2',
    'movs r1,#4,ror #2', 'movw r1,#4,#2', 'mul r1,r2,#4,#2',
    '.thumb; movs r1,#4,#2', '.thumb; adds r1,r2,#4,#2',
)


def check(tmp, name, body, expected):
    compare(tmp, name, 'arm', body)
    source = ('.syntax unified\n.arm\nmain: ' + body + '; bx lr\n').encode()
    lowered = run([tmp / 'lower'], input=source, check=True, capture_output=True)
    run(['cc', '-std=c99', '-x', 'c', '-', '-o', tmp / 'native'],
        input=lowered.stdout, check=True)
    result = run([tmp / 'native'], timeout=5, capture_output=True)
    assert (result.returncode, result.stdout, result.stderr) == (expected, b'', b''), (name, result)


if __name__ == '__main__':
    if not __debug__:
        raise RuntimeError('The shared ARM comparison requires Python assertions')
    with TemporaryDirectory(prefix='arm32-rotate-') as folder:
        tmp = Path(folder)
        run(['clang-19', '--target=armv7-linux-gnueabi', '-x', 'assembler',
             '-c', '-', '-o', tmp / 'start.o'], input=START, check=True)
        run(['cc', '-std=c99', '-Wall', '-Wextra', '-Werror', HERE / 'arm32.c',
             '-o', tmp / 'lower'], check=True)
        check(tmp, 'rotate-carry', BODY, 37)
        for i, (op, incoming, low, outgoing) in enumerate(CASES):
            body = (f'mov r1,#0; mov r2,#0; cmp r2,#{1 - incoming}; {op}; '
                    'adc r0,r2,#0; eor r0,r1,r0,lsl #1')
            check(tmp, f'rotate-{i}', body, low ^ (outgoing << 1))
        for body in INVALID:
            bad = run([tmp / 'lower'], input=body.encode(), capture_output=True)
            assert bad.returncode == 1 and not bad.stdout and b'ARM line' in bad.stderr, body
    print(f'{len(CASES) + 1} native and saved ZX rotate checks, {len(INVALID)} rejected inputs')
