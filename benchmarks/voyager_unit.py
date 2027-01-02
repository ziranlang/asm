"""Time the ordered NASM unit callback only, without IR emission or ZX packing."""
import ctypes as C
from pathlib import Path
import statistics
import sys
import tempfile
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tests'))
from nasm_voyager_linux import SDK, Source, linux_sources, lower, run


def main():
    root = SDK.parents[1] / 'kryon/voyager'
    sources = {path: (root / path).read_bytes() for path in linux_sources(root)}
    with tempfile.TemporaryDirectory() as wd:
        library = Path(wd) / 'asm.so'
        run('cc', '-O2', '-std=c99', '-shared', '-fPIC', 'ziran_asm.c',
            'tests/voyager_unit.c', '../elf/ziran_elf.c', '-lm', '-o', library)
        direct = C.CDLL(str(library)).voyager_unit
        direct.argtypes = [C.POINTER(Source), C.c_size_t, C.POINTER(C.c_size_t), C.c_char_p, C.c_size_t]
        timings = []
        for i in range(6):
            stats = (C.c_size_t * 4)()
            begin = time.monotonic()
            lower(direct, root, sources, stats=stats)
            elapsed = 1000 * (time.monotonic() - begin)
            if not i:
                expected = list(stats)
                print(f'{stats[0]} steps, {stats[1]} sections, warm-up {elapsed:.2f} ms')
            else:
                if list(stats) != expected:
                    raise RuntimeError('Unit layout changed during measurement')
                timings.append(elapsed)
        print('Measured ms', *(f'{t:.2f}' for t in timings))
        print(f'Median {statistics.median(timings):.2f} ms')


if __name__ == '__main__':
    main()
