"""Clang tiny-model PIC literal loads of GOT addresses and TLS offsets."""
from pathlib import Path
import runpy
import shutil
import tempfile

tls = runpy.run_path(str(Path(__file__).with_name('arm64-tls.py')))
units = tls['units']
compile_unit = units['compile_unit']
fx = units['fx']
SOURCE = b'''
extern long a[], (*op)(long);
extern _Thread_local long slot;
extern long adjust(long) __attribute__((weak));
long fetch(long i) {
    long value = op(a[i]) + slot++;
    return adjust ? adjust(value) : value;
}
'''
DATA = b'''
long a[] = {11, -7, 3, 9};
static long twice(long x) { return 2*x; }
long (*op)(long) = twice;
_Thread_local long slot = 13;
'''


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='arm64-tiny-') as folder:
        tmp = Path(folder)
        lower = fx['lower_driver'](tmp)
        code = compile_unit(SOURCE, '-mcmodel=tiny', '-ftls-model=initial-exec')
        for token in (b':got:op', b':got:a', b':gottprel:slot', b':got:adjust'):
            if token not in code:
                raise RuntimeError(f'missing tiny-model operand {token}')
        data = compile_unit(DATA, '-mcmodel=tiny')
        adjust = compile_unit(b'long adjust(long x) { return x - 19; }')
        probes = [f'mov w0,#{i}; bl fetch; fmov d0,x0' for i in (0, 1, 2, 3, 3, 2, 1, 0)]
        main, _ = fx['observations'](probes, '\n.text\n', '')
        # LLD 19 cannot link R_AARCH64_TLSIE_LD_GOTTPREL_PREL19 (543).
        ld = shutil.which('aarch64-linux-gnu-ld')
        if not ld:
            raise RuntimeError('tiny TLS test requires GNU binutils-aarch64-linux-gnu on PATH')
        for order in ([code, data], [data, adjust, code]):
            units['verify'](tmp, lower, [main, *order], probes, startup=tls['STARTUP'],
                            linker='--ld-path=' + ld)
        for body in ('ldr x2,:got:missing', 'ldr x1,:gottprel:main', 'ldr x1,:got:main+8',
                     'ldr x2,:got:x\n.section .tdata,"awT",@progbits\nx: .quad 1'):
            units['reloc']['reject'](lower, body)
