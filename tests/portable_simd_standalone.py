"""Exercise pending SIMD hooks via compiler stdin while the SDK inputs are held."""
import signal
import tempfile
from pathlib import Path
from portable_memory import MODULE, check, run, COMPILER, READER, RUNNER
from portable_simd_compare import NASM, FAULTS


def lower_tool(path):
    source = check('cc', '-std=c99', '-E', MODULE / 'ziran_asm.c').decode()
    def insert(marker, code):
        nonlocal source
        assert source.count(marker) == 1, marker
        source = source.replace(marker, code + '\n' + marker)
    insert('static int lower_vector(', (MODULE / 'portable_simd_compare.inc').read_text())
    insert('if (n == 2 + vex && d.kind == XMM && v[n - 1].kind == XMM', '''
  if (!strcmp(op, "pmovmskb")) return simd_byte_mask(a, d, s, n, vex);
  if (!strcmp(op, "cmpps") || !strcmp(op, "roundps"))
    return simd_compare_or_round(a, v, n, vex, !strcmp(op, "cmpps"));''')
    insert('int len = encode_x86_operands(a->mode', 'op = simd_compare_alias(op, v, &n);')
    check('cc', '-std=c99', '-Wall', '-Wextra', '-Werror', '-pedantic',
          MODULE / 'tests/portable_memory.c', MODULE / '../elf/ziran_elf.c',
          '-x', 'cpp-output', '-', '-lm', '-o', path, input=source.encode())


with tempfile.TemporaryDirectory(prefix='asm-simd-') as folder:
    tmp = Path(folder)
    lower, host, asm, obj, ref, src, image = (tmp / f for f in
        ('lower', 'host', 'ref.asm', 'ref.o', 'ref', 'test.c', 'test.zx'))
    lower_tool(lower)
    for bad in ('vroundps zmm0,zmm1,1', 'pmovmskb ax,xmm1', 'vcmpps k1,ymm2,ymm3,2',
                'cmpltps xmm0,xmm1,1', 'vroundps xmm0,ymm1,0', 'cmpps xmm0,xmm1,main'):
        actual = run(lower, 'intel', input=f'bits 64\nmain:\n{bad}\nret\n'.encode())
        assert actual.returncode == 1 and not actual.stdout, bad
    for name, body in {**NASM, **FAULTS}.items():
        intel = name in NASM
        prefix = 'bits 64\nsection .text\nglobal main' if intel else '.text\n.globl main'
        source = (prefix + '\nmain:\n' + body.replace('; ', '\n') + '\n').encode()
        if intel:
            asm.write_bytes(source)
            check('nasm', '-felf64', asm, '-o', obj)
            check('cc', '-no-pie', '-Wl,-z,noexecstack', obj, '-o', ref)
            assert run(ref).returncode == 73, name
        src.write_bytes(check(lower, 'intel' if intel else 'gas', input=source))
        check('cc', '-std=c99', '-pedantic-errors', src, '-lm', '-o', host)
        check(COMPILER, 'build', src, '--target', 'zx', '-o', image)
        check(READER, image)
        results = [run(host).returncode, run(RUNNER, image).returncode]
        assert results == [73 if intel else -signal.SIGABRT] * 2, (name, results)
        print(name, *results)
