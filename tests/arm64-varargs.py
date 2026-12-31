"""Exercise AAPCS64 register saves, stack overflow arguments and console imports."""
from pathlib import Path
import runpy
import tempfile

units = runpy.run_path(str(Path(__file__).with_name('arm64-units.py')))
fx = units['fx']
compile_unit = units['compile_unit']
COLLECT = b'''
long collect(long n, ...) {
    __builtin_va_list args;
    __builtin_va_start(args,n);
    long value=1;
    while(n--) {
        long a=__builtin_va_arg(args,long);
        double b=__builtin_va_arg(args,double);
        value=value*7+a+(long)b;
    }
    __builtin_va_end(args);
    return value;
}
'''
CALLER = b'''
extern long collect(long,...);
extern int getchar(void), putchar(int);
int (*volatile input)(void) = getchar;
int (*volatile output)(int) = putchar;
long (*volatile fold)(long,...) = collect;
long invoke(long n) {
    long x=input();
    return fold(n,x,1.,x+1,2.,x+2,3.,x+3,4.,x+4,5.,
                x+5,6.,x+6,7.,x+7,8.,x+8,9.,x+9,10.);
}
int emit(int x) { return output(x); }
'''
GETCHAR = b'''.text
.global getchar
getchar:
    sub sp,sp,#16
    mov x0,#0
    mov x1,sp
    mov x2,#1
    mov x8,#63
    svc #0
    cmp x0,#1
    ldrb w1,[sp]
    csinv w0,w1,wzr,eq
    add sp,sp,#16
    ret
'''


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='arm64-varargs-') as folder:
        tmp = Path(folder)
        lower = fx['lower_driver'](tmp)
        caller = compile_unit(CALLER)
        assert all(b'.xword\t'+name in caller for name in (b'getchar', b'putchar', b'collect'))
        probes = [f'mov x0,#{i}; bl invoke; cmp x0,#0; fmov d0,x0' for i in range(11)]
        probes += ['adrp x9,:got:getchar; ldr x9,[x9,:got_lo12:getchar]; blr x9; '
                   'cmp w0,#0; fmov d0,x0'] * 2
        main, _ = fx['observations'](probes, '\n.text\n', '')
        main = main.replace(b'bl putchar', b'bl emit')
        for opt in ('-O0', '-O2'):
            collector = compile_unit(COLLECT, opt)
            units['verify'](tmp, lower, [main, caller, collector], probes, reference=[GETCHAR],
                            stdin=bytes([0, 1, 91, 254, 5, 13, 20, 128, 7, 115, 255, 173]))
        for body in ('.data\n.quad putchar+1', 'adrp x8,:got:getchar+8', 'bl getchar,x1'):
            units['reloc']['reject'](lower, body)
