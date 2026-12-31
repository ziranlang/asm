"""Focused ARM modified-immediate carry check, using the shared saved-ZX test."""
from pathlib import Path
from subprocess import run
from tempfile import TemporaryDirectory

from arm32 import START, compare

# 4 ROR 2 is 1. Unlike unrotated #1, the explicit rotation clears C.
BODY = 'mov r0,#0; cmp r0,r0; movs r1,#4,#2; bcs 1f; mov r0,#37; 1:'

if __name__ == '__main__':
    if not __debug__:
        raise RuntimeError('The shared ARM comparison requires Python assertions')
    with TemporaryDirectory(prefix='arm32-rotate-') as folder:
        tmp = Path(folder)
        run(['clang-19', '--target=armv7-linux-gnueabi', '-x', 'assembler',
             '-c', '-', '-o', tmp / 'start.o'], input=START, check=True)
        compare(tmp, 'rotate-carry', 'arm', BODY)
