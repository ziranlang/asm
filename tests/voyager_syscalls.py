"""Link the same Voyager wrappers as NASM, portable C99 and a saved ZX image."""
from nasm_link import SDK, check
from nasm_voyager_linux import build_api, lower

ROOT = SDK.parents[1] / 'kryon/voyager'


def compare(work, fixture, verify):
    files = ['src/sys.asm', 'src/sys/ipc.asm']
    driver = work / 'driver.asm'
    driver.write_text(fixture(False))
    objects = []
    for path in [driver, *(ROOT / f for f in files)]:
        obj = work / (path.stem + '.o')
        check('nasm', '-felf64', '-I' + str(ROOT / 'include') + '/', path, '-o', obj)
        objects.append(obj)
    ref = work / 'reference'
    check('cc', '-no-pie', '-Wl,-z,noexecstack', *objects, '-o', ref)
    verify(work, ref)
    sources = {'driver.asm': fixture(True).encode(), **{f: (ROOT / f).read_bytes() for f in files}}
    source, native, image = work / 'ipc.c', work / 'native', work / 'ipc.zx'
    error = lower(build_api(work), ROOT, sources, source)
    assert not error, error
    check('cc', '-std=c99', '-pedantic-errors', source, '-lm', '-o', native)
    verify(work, native)
    check(SDK / 'build/ziran-compile', 'build', source, '--target', 'zx', '-o', image)
    check(SDK / 'spec/zx-spec/build/zx01-check', image)
    verify(work, SDK / 'build/ziran-run', image)
