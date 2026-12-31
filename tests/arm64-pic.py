"""AArch64 small PIC and full PIC across GCC and Clang application units."""
import os
from pathlib import Path
import runpy
import shutil
import tempfile

units = runpy.run_path(str(Path(__file__).with_name('arm64-units.py')))
fx = units['fx']
HEADER = b'''
extern long values[],bias,*cursor;
extern long (*hook)(long),adjust(long);
extern const long hidden[] __attribute__((visibility("hidden")));
extern long optional __attribute__((weak));
'''
CLIENT = b'''
long apply(long k) {
    long old = bias++;
    long value = adjust(values[k] + old);
    *cursor += k-2;
    return hook(value + hidden[514+k]) + *cursor + (&optional ? optional : 0);
}
long check(long k) {
    return (cursor-values)*31 + (hook==adjust)*7 + values[k] + bias;
}
'''
DATA = b'''
long values[] = {41, -37, 255, 19, 91, -100, 17, 57};
long bias = 13;
long *cursor = values+3;
long (*hook)(long) = adjust;
const long hidden[522] = {[514]=7,5,3,11,-31,47,89,127};
'''
HELPER = b'''
long adjust(long x) { return (x*5) ^ bias; }
long change(long x) { cursor = values+(x&7); return *cursor; }
'''
# The last data unit deliberately leaves only one GOT slot in the first
# page. A low-12-bit truncation would read unrelated data for every later slot.
BOUNDARY = b'''.file "boundary.s"
.data
.balign 4096
.space 4088
'''


# Cross-check the same addresses via one shared page, a symbol-specific
# page, a literal load and an interior pointer relocated by the linker.
ADDRESSES = b'''.file "addresses.s"
.text
.global address_check
address_check:
    adrp x8,_GLOBAL_OFFSET_TABLE_
    ldr x9,[x8,:gotpage_lo15:values]
    ldr x10,[x8,:gotpage_lo15:cursor]
    ldr x11,[x8,:gotpage_lo15:adjust]
    adrp x12,:got:cursor
    ldr x12,[x12,:got_lo12:cursor]
    ldr x13,:got:adjust
    sub x10,x10,x12
    sub x11,x11,x13
    orr x0,x10,x11
    ldr x12,[x12]
    sub x12,x12,x9
    add x0,x0,x12
    adrp x14,hidden+4112
    add x14,x14,:lo12:hidden+4112
    ldr x15,interior
    sub x15,x15,x14
    add x0,x0,x15
    ret
.section .data.rel.ro,"aw"
.balign 8
interior: .xword hidden+4112
'''


def compile_pic(cc, src, pic):
    flags = ['-O2', '-ffreestanding', pic, '-fno-plt']
    if Path(cc[0]).name == 'cc1':
        return fx['checked'](*cc, '-quiet', *flags, '-o', '-', '-', data=HEADER+src)
    return fx['checked'](*cc, *flags, '-S', '-x', 'c', '-', '-o', '-', data=HEADER+src)


def suite(tmp, lower, gcc, linker):
    clang = fx['CLANG']
    probes = [f'mov x0,#{i}; bl {fn}; cmp x0,#0; fmov d0,x0' for i in (0, 3, 7, 1, 5, 4, 6, 2)
              for fn in ('apply', 'check', 'change', 'address_check', 'apply')]
    main, _ = fx['observations'](probes, '\n.text\n', '')
    client = compile_pic(gcc, CLIENT, '-fpic')
    helper = compile_pic(gcc, HELPER, '-fpic')
    if b'_GLOBAL_OFFSET_TABLE_' not in client or b':gotpage_lo15:' not in client:
        raise RuntimeError('missing GCC small-PIC GOT page load')
    # Check the relocation in a GNU-assembled GCC object independently of
    # the Clang assembler used by the common linked comparison harness.
    obj = tmp / 'gcc-small.o'
    fx['checked']('aarch64-linux-gnu-as', '-o', obj, '-', data=client)
    relocs = fx['checked']('aarch64-linux-gnu-readelf', '-Wr', obj)
    if b'R_AARCH64_LD64_GOTPAGE_LO15' not in relocs:
        raise RuntimeError('missing GNU GOT page relocation')
    full = compile_pic(clang, CLIENT, '-fPIC')
    if b':got_lo12:' not in full or b':got:adjust' not in full:
        raise RuntimeError('missing Clang GOT call')
    data = compile_pic(clang, DATA, '-fPIC')
    defined = compile_pic(clang, b'long optional=29;', '-fPIC')
    tiny = units['compile_unit'](HEADER+CLIENT, '-mcmodel=tiny', '-fno-plt')
    if b':got:values' not in tiny or b':got_lo12:values' in tiny:
        raise RuntimeError('missing Clang GOT literal')
    for objects in ([tiny, helper, data], [client, data, helper], [helper, data, client, defined],
                    [full, compile_pic(gcc, DATA, '-fPIC'), helper],
                    [client, compile_pic(clang, HELPER, '-fPIC'), data, defined]):
        units['verify'](tmp, lower, [main, *objects, ADDRESSES, BOUNDARY], probes, linker='--ld-path='+linker)

    for body in ('ldr w1,[x0,:gotpage_lo15:main]', 'str x1,[x0,:gotpage_lo15:main]',
                 'ldr x1,[w0,:gotpage_lo15:main]', 'ldr x1,[x0,:gotpage_lo15:missing]',
                 'ldr x1,[x0,:gotpage_lo15:main+8]', 'ldr x1,[x0,:gotpage_lo15:main]!',
                 'ldr x1,[x0,:gotpage_lo15:slot]\n.section .tdata,"awT",@progbits\nslot: .quad 1',
                 'adrp x1,_GLOBAL_OFFSET_TABLE_+1',
                 'ldr x0,[x1,:gotpage_lo15:main]\n.data\n.space 28672'):
        units['reloc']['reject'](lower, body)


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='arm64-pic-') as folder:
        tmp = Path(folder)
        gcc = [os.environ.get('AARCH64_GCC', 'aarch64-linux-gnu-gcc')]
        ld = shutil.which('aarch64-linux-gnu-ld')
        if not ld:
            raise RuntimeError('AArch64 GNU ld is required on PATH')
        suite(tmp, fx['lower_driver'](tmp), gcc, ld)
