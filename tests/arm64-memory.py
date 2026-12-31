"""Compare AAPCS64 memory imports against separately linked freestanding C."""
from pathlib import Path
import runpy
import signal
import tempfile

units = runpy.run_path(str(Path(__file__).with_name('arm64-units.py')))
fx = units['fx']
compile_unit = units['compile_unit']
HEADER = b'''
typedef unsigned char byte;
typedef unsigned long size;
'''
# Only the native reference gets these definitions. Snapshot overlapping data.
REFERENCE = HEADER + b'''
void *memcpy(byte *d, const byte *s, size n) {
    for (size i=0; i<n; i++) d[i]=s[i];
    return d;
}
void *memmove(byte *d, const byte *s, size n) {
    byte snap[96];
    if (n>sizeof snap) __builtin_trap();
    memcpy(snap,s,n);
    return memcpy(d,snap,n);
}
void *memset(byte *d, int c, size n) {
    for (size i=0; i<n; i++) d[i]=c;
    return d;
}
int memcmp(const byte *a, const byte *b, size n) {
    for (size i=0; i<n; i++) if(a[i]!=b[i]) return a[i]-b[i];
    return 0;
}
int bcmp(const byte *a, const byte *b, size n) { return memcmp(a,b,n)!=0; }
const byte *memchr(const byte *p, int c, size n) {
    while(n--) { if(*p==(byte)c) return p; ++p; }
    return 0;
}
'''
SOURCE = HEADER + b'''
extern int bcmp(const void *,const void *,size);
extern void *memmove(void *,const void *,size);
void *(*volatile shift)(void *,const void *,size) = memmove;
static byte block[96];
static const byte text[64] = {255,0,7,131,2,5,255,73,81,250,6,37,13,75,1};
size sample(size n, size rev) {
    byte *p=block+1;
    __builtin_memset(block,0x1ab,sizeof block);
    __builtin_memcpy(p,text,n);
    byte *d=p+(rev?0:7), *s=p+(rev?7:0);
    if(shift(d,s,n)!=d) return 1;
    __builtin_memmove(s,d,n);
    __builtin_memset(p+4,0x1fe,n);
    const byte *q=__builtin_memchr(p,0x1fe,n);
    size result=(q?q-p:99)+bcmp(p,text,n)*128;
    result=result*256+__builtin_memcmp(text,p,n);
    for(size i=0;i<96;i++) result=result*31+block[i];
    return result;
}
void *tail(void *p,int c,size n) { return __builtin_memset(p,c,n); }
'''


def check(tmp, lower):
    code = compile_unit(SOURCE, '-fno-vectorize', '-fno-slp-vectorize', '-Oz')
    for name in (b'memmove', b'memcpy', b'memset', b'bcmp', b'memcmp', b'memchr'):
        if b'bl\t'+name+b'\n' not in code:
            raise RuntimeError(f'missing generated call {name}')
    assert b'b\tmemset\n' in code and b'.xword\tmemmove' in code
    probes = [f'mov x0,#{n}; mov x1,#{rev}; bl sample; cmp x0,#0; fmov d0,x0'
              for n in (0, 1, 3, 4, 5, 7, 8, 13, 16, 29, 48, 64) for rev in (0, 1)]
    for call in ('bl tail', 'adrp x3,:got:memset; ldr x3,[x3,:got_lo12:memset]; blr x3'):
        probes.append('sub sp,sp,#16; str xzr,[sp]; mov x0,sp; mov x1,#511; mov x2,#7; '
                      + call + '; cmp sp,x0; ldr x0,[sp]; add sp,sp,#16; fmov d0,x0')
    for name in ('memmove', 'memcpy', 'memset', 'memchr', 'memcmp', 'bcmp'):
        probes.append(f'mov x0,#-1; mov x1,#-1; mov x2,#0; bl {name}; cmp x0,#0; fmov d0,x0')
    for offset, count in ((3, 1), (4, 4), (2, 0)):
        probes.append('sub sp,sp,#16; str xzr,[sp]; ldxr w3,[sp]; '
                      f'add x0,sp,#{offset}; mov x1,#57; mov x2,#{count}; bl memset; '
                      'stxr w0,wzr,[sp]; add sp,sp,#16; cmp x0,#0; fmov d0,x0')
    main, _ = fx['observations'](probes, '\n.text\n', '')
    units['verify'](tmp, lower, [main, code], probes, reference=[compile_unit(REFERENCE)])
    for body in ('bl memmove8', 'bl memset,x2', 'cbz x0,memcpy', '.data\n.word memchr+4'):
        units['reloc']['reject'](lower, body)
    saved = runpy.run_path(str(Path(__file__).with_name('arm64-atomic.py')))['saved']
    for body in ('mov x0,#4095; mov x2,#1; b memset',
                 'sub x0,sp,#8; mov x1,sp; mov x2,#1; b memcpy',
                 'sub x0,sp,#8; mov x2,#0x100000000; b memchr',
                 'sub x0,sp,#8; mov x1,x0; mov x2,#-1; b memcmp'):
        if saved(tmp, body).returncode != -signal.SIGABRT:
            raise RuntimeError(f'accepted bad memory range: {body}')
    probes = ['bl memcpy; fmov d0,x0']
    main, _ = fx['observations'](probes, '\n.text\n', '')
    units['verify'](tmp, lower, [main, b'.file "override"\n.global memcpy\nmemcpy: mov w0,#73; ret\n'], probes)


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='arm64-memory-') as folder:
        tmp = Path(folder)
        check(tmp, fx['lower_driver'](tmp))
