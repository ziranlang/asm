"""Strict Linux Voyager integration: python3 -B tests/nasm_voyager_linux.py [voyager]

Build the real ELF reference, then lower all translation units together. A
failure is never waived by the baseline. Single-file probes explain progress
through the first failing statement or link check, not standalone executables.
The optional --report path receives tab-separated diagnostics even on failure.
Run in an SDK checkout with cc, NASM, GNU binutils and the built SDK compiler
and independent ZX reader. No source is rewritten and no main is supplied.
"""
import argparse
from collections import Counter
import ctypes as C
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
from nasm_link import Includes, MODULE, READ, SDK, Source

BASELINE = Path(__file__).with_suffix('.tsv')
DIRECTORIES = ('', 'cli', 'dom', 'js', 'media', 'net', 'render', 'sys')


def run(*args, cwd=MODULE):
    return subprocess.run(args, cwd=cwd, env=dict(os.environ, LC_ALL='C', ZIRAN_ROOT=str(SDK)),
                          check=True, stdout=subprocess.PIPE, timeout=120).stdout


def linux_sources(root):
    # Mirror the two Bash globs in the reference, including their order. Never
    # recursively pick up the macOS or Win64 providers beneath src/sys.
    script = (root / 'tests/linux-reference.sh').read_text()
    pattern = 'src/*.asm src/{' + ','.join(DIRECTORIES[1:]) + '}/*.asm'
    commands = [line.strip() for line in script.splitlines()]
    if (f'for source in {pattern}; do' not in commands or
            'nasm -f elf64 -Iinclude/ -o "$object" "$source"' not in commands):
        raise ValueError('Voyager Linux source selection or NASM flags changed; review the test')
    paths = []
    for directory in DIRECTORIES:
        files = sorted((root / 'src' / directory).glob('[!.]*.asm'), key=os.fsencode)
        if not files:
            raise ValueError(f'No Linux sources under src/{directory}')
        paths.extend(p.relative_to(root).as_posix() for p in files)
    return paths


def reference(root, paths, work):
    providers = {}
    objects = []
    for i, path in enumerate(paths):
        obj = work / f'{i}.o'
        run('nasm', '-f', 'elf64', '-Iinclude/', '-o', obj, path, cwd=root)
        objects.append(obj)
        for line in run('nm', '-g', '--defined-only', '-P', obj).decode().splitlines():
            providers[line.split()[0]] = path
    run('ld', '-static', '-s', '-z', 'noexecstack', '-o', work / 'voyager', *objects)
    return providers


def build_api(work):
    library = work / 'asm.so'
    run('cc', '-std=c99', '-pedantic', '-Wall', '-Wextra', '-Werror', '-shared', '-fPIC',
        'ziran_asm.c', '../elf/ziran_elf.c', '-lm', '-o', library)
    api = C.CDLL(str(library)).ziran_asm_lower_nasm
    api.argtypes = [C.POINTER(Source), C.c_size_t, C.POINTER(C.c_void_p), C.c_char_p, C.c_size_t]
    api.restype = C.c_int
    return api


def lower(api, root, sources, output=None):
    buffers = {}
    failures = []

    @READ
    def include(_, parent, name, resolved, size):
        # NASM runs at the project root with -Iinclude/. The module itself
        # handles conditional inclusion, macro lifetimes and __OUTPUT_FORMAT__.
        try:
            for directory in (root, root / 'include'):
                path = directory / os.fsdecode(name)
                if path.is_file():
                    if path not in buffers:
                        buffers[path] = os.fsencode(path), C.create_string_buffer(path.read_bytes())
                    key, data = buffers[path]
                    resolved[0], size[0] = key, len(data) - 1
                    return C.addressof(data)
            raise FileNotFoundError(f'{os.fsdecode(parent)} includes {os.fsdecode(name)}')
        except Exception as exc:
            # ctypes otherwise swallows Python exceptions from callbacks.
            failures.append(exc)
            return None

    inputs = (Source * len(sources))()
    for i, (path, text) in enumerate(sources.items()):
        reader = Includes(None, os.fsencode(path), include)
        inputs[i] = Source(text, len(text), C.pointer(reader))
    program, error = C.c_void_p(), C.create_string_buffer(1024)
    ok = api(inputs, len(inputs), C.byref(program), error, len(error))
    try:
        if failures:
            raise failures[0]
        if bool(ok) != bool(program.value) or bool(ok) == bool(error.value):
            raise RuntimeError('Invalid NASM API result or missing diagnostic')
        if ok and output:
            output.write_bytes(C.string_at(program))
        return error.value.decode()
    finally:
        C.CDLL(None).free(program)


def probe(api, root, path, text, providers):
    error = lower(api, root, {path: text})
    prefix = f'source 1 ({path}): '
    if error.startswith(prefix):
        detail = error[len(prefix):]
        if detail.startswith('expanded line '):
            return 'statement', detail
        if detail == 'invalid NASM declaration':
            weak = re.search(rb'(?m)^extern [^\n]*:weak[^\n]*', text)
            if weak:
                detail += ' (source contains ' + weak[0].decode() + ')'
        return 'source', detail
    if error.startswith('unresolved extern: '):
        name = error.split(': ', 1)[1]
        return 'import', f'{name} (ELF provider: {providers.get(name, "missing")})'
    if error == 'NASM link requires global main':
        return 'entry', error
    return ('link', error) if error else ('lowered', 'C99 emitted')


def summarize(rows):
    counts = Counter(stage for stage, _ in rows.values())
    reached = sum(counts[k] for k in ('entry', 'import', 'link', 'lowered'))
    stages = ', '.join(f'{stage}={counts[stage]}' for stage in sorted(counts))
    return f'{reached}/{len(rows)} reached linkage ({stages})'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('voyager', type=Path, nargs='?', default=SDK.parents[1] / 'kryon/voyager')
    parser.add_argument('--report', type=Path)
    args = parser.parse_args()
    root = args.voyager.resolve()
    paths = linux_sources(root)
    sources = {path: (root / path).read_bytes() for path in paths}
    with tempfile.TemporaryDirectory(prefix='voyager-linux-') as folder:
        work = Path(folder)
        api = build_api(work)
        providers = reference(root, paths, work)
        print(f'Linked {len(paths)} Linux ELF objects. _start={providers.get("_start")}, '
              f'main={providers.get("main")}')
        program = work / 'voyager.c'
        error = lower(api, root, sources, program)
        print('Combined NASM API:', error or 'C99 emitted')
        rows = {path: probe(api, root, path, text, providers) for path, text in sources.items()}
        baseline = {}
        for line in BASELINE.read_text().splitlines():
            if line and not line.startswith('#'):
                path, stage, detail = line.split('\t', 2)
                baseline[path] = (stage, detail)
        report = ''.join(f'{path}\t{stage}\t{detail}\n' for path, (stage, detail) in rows.items())
        if args.report:
            if args.report.resolve() == BASELINE.resolve():
                raise ValueError('Review measured changes before editing the baseline')
            args.report.write_text(report)
        for path, result in rows.items():
            marker = '=' if baseline.get(path) == result else '*'
            print(marker, path, *result)
        print('Isolated baseline:', summarize(baseline))
        print('Isolated current: ', summarize(rows), '(* changed)')
        missing = baseline.keys() - rows.keys()
        if missing:
            raise ValueError(f'Missing Linux sources: {sorted(missing)}')
        if error:
            print('FAIL: combined NASM lowering:', error, file=sys.stderr)
            return 1
        image = work / 'voyager.zx'
        run(SDK / 'build/ziran-compile', 'build', program, '--target', 'zx', '-o', image)
        run(SDK / 'spec/zx-spec/build/zx01-check', image)
        print('PASS: complete Voyager Linux input produced a verified ZX image')
        return 0


if __name__ == '__main__':
    sys.exit(main())
