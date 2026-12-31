"""Link GCC and Clang local-exec TLS address sequences against real PT_TLS."""
import os
from pathlib import Path
import runpy
import shutil
import tempfile

tls = runpy.run_path(str(Path(__file__).with_name('arm64-tls.py')))
units = tls['units']
fx = units['fx']
DATA = b'''
_Thread_local long values[6] = {-13, 37, 71, -1, 19, 5};
_Thread_local long total;
long check(long i) {return values[i] ^ total;}
'''
CLIENT = b'''
extern _Thread_local long values[], total;
static _Thread_local long seed = 17;
long change(long i) {
    seed += i*3-2;
    values[i] += seed;
    total += values[i];
    return total ^ seed;
}
'''
# Position values at TP+4080. The +24 addend carries into the high group.
PAD = b'''.file "pad.s"
.section .tdata,"awT",@progbits
.balign 8
.zero 4064
'''
ADDRESS = b'''.file "address.s"
.text
.global inspect
inspect:
    mrs x1,tpidr_el0
    movz x2,#:tprel_g2:values+24
    movk x2,#:tprel_g1_nc:values+24
    movk x2,#:tprel_g0_nc:values+24
    ldr x3,[x1,x2]
    add x4,x1,#:tprel_hi12:values+24,lsl #12
    add x4,x4,#:tprel_lo12_nc:values+24
    ldr x5,[x4]
    movz x6,:tprel_g0:values+40
    ldr x7,[x1,x6]
    movz x8,:tprel_g1:values-8
    movk x8,:tprel_g0_nc:values-8
    add x8,x1,x8
    ldr x8,[x8,#8]
    add x0,x3,x5
    add x0,x0,x7
    eor x0,x0,x8
    movz x9,#:tprel_g1:values+65535
    movk x9,#:tprel_g0_nc:values+65535
    sub x9,x9,x2
    add x0,x0,x9
    ret
'''


def compile_tls(source, bits, gcc):
    flags = ['-ftls-model=local-exec', f'-mtls-size={bits}']
    if not gcc:
        return units['compile_unit'](source, *flags)
    cc = os.environ.get('AARCH64_GCC', 'aarch64-linux-gnu-gcc')
    args = ['-quiet'] if Path(cc).name == 'cc1' else ['-S', '-x', 'c']
    return fx['checked'](cc, *args, '-O2', '-ffreestanding', '-fPIC', *flags,
                         '-', '-o', '-', data=source)


def suite(tmp, lower):
    probes = [f'mov x0,#{i}; bl {fn}; cmp x0,#0; fmov d0,x0'
              for i in (3, 0, 4, 5, 2, 1, 3) for fn in ('change', 'check', 'inspect')]
    main, _ = fx['observations'](probes, '\n.text\n', '')
    # LLD 19 does not implement R_AARCH64_TLSLE_ADD_TPREL_LO12 (550).
    linker = shutil.which('aarch64-linux-gnu-ld')
    if not linker:
        raise RuntimeError('AArch64 GNU ld is required on PATH')
    for bits in (32, 24, 12):
        for gcc in (True, False):
            client = compile_tls(CLIENT, bits, gcc)
            data = compile_tls(DATA, bits, not gcc)
            generated = client if gcc else data
            token = {32: b'#:tprel_g1:', 24: b'#:tprel_hi12:', 12: b'#:tprel_lo12:'}[bits]
            if token not in generated or (bits == 24 and b'lsl #12' not in generated):
                raise RuntimeError(f'missing GCC TLS sequence {token}')
            if bits == 32 and any(b':tprel_g0_nc:' not in obj for obj in (client, data)):
                raise RuntimeError('missing MOVK relocation')
            objects = [main, data, client, ADDRESS]
            if bits != 12:
                objects.insert(1, PAD)
            units['verify'](tmp, lower, objects, probes, startup=tls['STARTUP'],
                            linker='--ld-path='+linker)
    decl = '.section .tdata,"awT",@progbits\nvalues: .quad 3\n.text\n'
    invalid = ('movz x0,:tprel_g1:missing', 'movz x0,:tprel_g1:main',
               'movz x0,:tprel_g3:values', 'movz w0,:tprel_g2:values',
               'movk x0,:tprel_g2_nc:values', 'movz x0,:tprel_g0:values+65535',
               'movz x0,:tprel_g1:values,lsl #16', 'movk sp,:tprel_g0_nc:values',
               'add x0,x1,#:tprel_hi12:values,lsl #11',
               'add x0,x1,#:tprel_lo12_nc:values,lsl #12',
               'add x0,x1,#:tprel_lo12:values+4096', 'add x0,x1,#:tprel_hi12:main,lsl #12')
    for body in invalid:
        units['reloc']['reject'](lower, decl + body)
    print(f'{len(invalid)} unsupported or invalid TLS relocations rejected')


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='arm64-tls-wide-') as folder:
        tmp = Path(folder)
        suite(tmp, fx['lower_driver'](tmp))
