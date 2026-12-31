"""AAPCS64 homogeneous aggregates across Clang and GCC translation units."""
import os
from pathlib import Path
import runpy
import tempfile

units = runpy.run_path(str(Path(__file__).with_name('arm64-units.py')))
fx = units['fx']
HEADER = b'''
typedef struct { float x,y; } Pair;
typedef struct { Pair a,b; } Four;
typedef struct { double x[3]; } Three;
typedef struct __attribute__((aligned(16))) { long a,b; } Aligned;
typedef struct __attribute__((aligned(32))) { Four f; Aligned tag; Three d; } Block;
typedef Four (*Transform)(Three,Four,Three,double,Four,Block);
typedef Block (*Update)(long,long,long,long,long,long,long,Aligned,Block,Four,Three);
extern Transform transform;
extern Update update;
extern Block run(Block,long);
typedef Three (*Gather)(Four,double,...);
extern Gather gather;
'''
CALLBACKS = b'''
/* Seven FP registers consumed. The next HFA spills as a whole, and even
   the subsequent scalar goes on the stack. */
static Four reorder(Three a,Four b,Three c,double x,Four d,Block e) {
    Four r={{b.a.y+c.x[0]+d.b.x, b.b.x+c.x[2]+e.f.a.x},
            {a.x[1]+x+d.a.y, a.x[0]+c.x[1]+e.d.x[2]+e.tag.b}};
    return r;
}
/* Seven integer registers consumed. The aligned pair cannot start in X7.
   FP arguments still use the independent vector register bank. */
static Block combine(long a,long b,long c,long d,long e,long f,long g,
                     Aligned t,Block r,Four v,Three h) {
    r.f=v;
    r.tag.a+=a+2*b+3*c+4*d+5*e+6*f+7*g+t.a;
    r.tag.b-=t.b;
    r.d.x[0]+=h.x[2]; r.d.x[1]-=h.x[0]; r.d.x[2]+=h.x[1];
    return r;
}
/* A three-double HFA can consume exactly the remaining V5..V7. A
   following two-float HFA and scalar must both use the stack. */
static Three collect(Four lead,double scale,...) {
    __builtin_va_list ap;
    __builtin_va_start(ap,scale);
    Three t=__builtin_va_arg(ap,Three);
    Pair p=__builtin_va_arg(ap,Pair);
    double extra=__builtin_va_arg(ap,double);
    Aligned tag=__builtin_va_arg(ap,Aligned);
    __builtin_va_end(ap);
    Three out={{t.x[2]+lead.a.x+scale+p.y, t.x[1]+lead.b.y+extra+tag.a,
                t.x[0]+lead.b.x+p.x-tag.b}};
    return out;
}
Gather gather=collect;
Transform transform=reorder;
Update update=combine;
'''
BRIDGE = b'''
Block run(Block b,long k) {
    Three other={{k+0.25,k-1.5,2*k+3.75}};
    Four more={{k+1,k+2},{k+3,k+4}};
    Four out=transform(b.d,b.f,other,k+0.5,more,b);
    Aligned t={k*5,k-11};
    other=gather(out,k+0.75,other,more.a,k-0.5,t);
    return update(k,2,3,4,5,6,k+7,t,b,out,other);
}
'''
CLIENT = b'''
static const Block seed={{{1.5f,-2.25f},{3.75f,4.5f}}, {109,-39}, {{13.5,-5.25,9.75}}};
unsigned long query(long k) {
    Block r=run(seed,k);
    unsigned long h=r.tag.a*31+r.tag.b;
    h=h*37+(long)(4*r.f.a.x); h=h*37+(long)(4*r.f.a.y);
    h=h*37+(long)(4*r.f.b.x); h=h*37+(long)(4*r.f.b.y);
    for(int i=0;i<3;i++) h=h*37+(long)(4*r.d.x[i]);
    return h;
}
'''


def compile_c(cc, source, opt):
    flags = [opt, '-ffreestanding', '-fPIC', '-ffp-contract=off']
    # The GCC C compiler can also be invoked directly in a cross-toolchain.
    if Path(cc[0]).name == 'cc1':
        return fx['checked'](*cc, '-quiet', *flags, '-o', '-', '-', data=source)
    return fx['checked'](*cc, *flags, '-S', '-x', 'c', '-', '-o', '-', data=source)


def suite(tmp, lower, compilers):
    memory = runpy.run_path(str(Path(__file__).with_name('arm64-memory.py')))
    runtime = units['compile_unit'](memory['REFERENCE'])
    probes = [f'mov x0,#{k}; bl query; cmp x0,#0; fmov d0,x0'
              for k in (-127, -29, -3, -1, 0, 1, 2, 5, 19, 53, 127, 313)]
    main, _ = fx['observations'](probes, '\n.text\n', '')
    for opt in ('-O2', '-O0'):
        groups = []
        for cc in compilers:
            client, bridge, callbacks = [compile_c(cc, HEADER+src, opt)
                                         for src in (CLIENT, BRIDGE, CALLBACKS)]
            if bridge.count(b'blr\t') < 3 or b':got:' not in bridge:
                raise RuntimeError(f'{cc} {opt}: missing indirect calls or GOT references')
            groups.append((client, bridge, callbacks))
        for outer, (client, _, callbacks) in zip(compilers, groups):
            for inner, (_, bridge, _) in zip(compilers, groups):
                print(f'{opt} client/callbacks={Path(outer[0]).name} bridge={Path(inner[0]).name}')
                units['verify'](tmp, lower, [main, client, bridge, callbacks], probes, reference=[runtime])


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='arm64-hfa-') as folder:
        tmp = Path(folder)
        gcc = os.environ.get('AARCH64_GCC', 'aarch64-linux-gnu-gcc')
        suite(tmp, fx['lower_driver'](tmp), [fx['CLANG'], [gcc]])
