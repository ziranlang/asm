"""AArch64 prefetch hints preserve registers, flags and the local monitor."""
from pathlib import Path
import runpy
import tempfile

fx = runpy.run_path(str(Path(__file__).with_name('arm64-fp-extra.py')))
fx['CLANG'].append('-march=armv8.9-a')
SOURCE = b'''
void fetch(const long *p, long i) {
    __builtin_prefetch(p+i);
    __builtin_prefetch(p+128,1,0);
}
'''


def workload():
    asm = fx['checked'](*fx['CLANG'], '-ffreestanding', '-O2', '-S', '-x', 'c', '-', '-o', '-',
                        data=SOURCE).decode()
    if asm.count('\tprfm\t') < 2:
        raise RuntimeError('missing Clang prefetch hints')
    hints = [f'prfm {access}{level}{policy},[x9]' for access in ('pld', 'pst', 'pli')
             for level in ('l1', 'l2', 'l3', 'slc') for policy in ('keep', 'strm')]
    hints += ['prfm #31,[sp,#32760]', 'prfm #0,[x9,x10]', 'prfm PLDL1KEEP,[sp,xzr,LSL #3]',
              'prfm #3,[x9,w10,uxtw]', 'prfm #4,[x9,w10,sxtw #3]', 'prfm #5,[x9,x10,sxtx #0]',
              'prfm #6,[x9,:lo12:values]', 'prfm #0,values', 'prfm #1,#-4', 'prfm #2,#4',
              'prfum #31,[sp,#-256]', 'prfum pstl2strm,[sp,#255]', 'prfum pldl1keep,[x9]',
              'mov x0,sp; mov x1,#1; bl fetch']
    probes = []
    for hint in hints:
        # x9 is deliberately outside guest memory. A hint must not dereference it.
        probes.append('sub sp,sp,#16; mov x9,#1; mov x10,#-1; str x9,[sp]; cmp x9,x10; '
                      f'ldxr x11,[sp]; {hint}; stxr w12,x10,[sp]; ldr x13,[sp]; '
                      'orr x12,x12,x9,lsl #1; fmov d0,x12; ins v0.d[1],x13; add sp,sp,#16')
    source, probes = fx['observations'](probes, '\n.data\n.balign 8\nvalues: .quad 9\n.text\n', asm)
    return source.replace(b'.arch armv8-a\n', b'.arch armv8.9-a\n'), probes


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='arm64-prefetch-') as folder:
        tmp = Path(folder)
        lower = fx['lower_driver'](tmp)
        fx['reject_forms'](lower, [
            'prfm #32,[sp]', 'prfm #-1,[sp]', 'prfm pldl4keep,[sp]', 'prfm #1,[sp,#1]',
            'prfm #0,[x1,#32768]', 'prfm #0,[x1,#-8]', 'prfm #2,[x3,w4]', 'prfm #0,[xzr]',
            'prfm #1,[w0]', 'prfm #1,[x2,x3,uxtx]', 'prfm #0,[x1,w2,uxtw #2]',
            'prfm #1,[sp,x2,lsl]', 'prfm #1,[sp,#8]!', 'prfm #1,[sp],#8', 'prfm #1,#2',
            'prfum #0,[x1,x2]', 'prfum #0,[sp,#-257]', 'prfum #1,[sp,#256]'], '')
        fx['verify'](tmp, True, lower, *workload())
