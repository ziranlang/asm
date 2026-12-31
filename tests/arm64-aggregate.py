"""Packed aggregate returns and independent AAPCS64 variadic cursors."""
from pathlib import Path
import runpy
import tempfile

units = runpy.run_path(str(Path(__file__).with_name('arm64-units.py')))
fx = units['fx']
compile_unit = units['compile_unit']
HEADER = b'''
typedef unsigned long U;
typedef struct __attribute__((packed)) { unsigned char tag; U value; short bias; } Small;
typedef struct __attribute__((packed)) {
    unsigned char head;
    Small pair[2];
    const unsigned char *text;
    U (*op)(U);
    unsigned char end;
} Record;
extern const Record records[2];
extern Record build(U, Small, Record);
extern Small change(Small,U);
extern U collect(U,...);
'''
DATA = b'''
static U triple(U x) { return x*3; }
static U mix(U x) { return x^(x>>7); }
static const unsigned char letters[]="alpha\\000beta\\377gamma";
const Record records[2]={
    {7,{{11,0xfedcba9876543210UL,-123},{255,55,2}},letters+1,triple,17},
    {9,{{19,0x8000000100000007UL,257},{77,0xffff,-3}},letters+7,mix,29}
};
'''
MAKER = b'''
Small change(Small s,U x){ s.value+=x; s.tag^=x; return s; }
Record build(U k, Small s, Record r) {
    r.pair[k&1]=change(s,r.op(k));
    r.pair[(k&1)^1].bias+=r.text[k%5];
    return r;
}
'''
CLIENT = b'''
U query(U k){
    const Record *src=records+(k&1);
    Record out=build(k,change(src->pair[1],k+1),*src);
    U result=out.op(out.pair[0].value)+out.text[k%5]+out.head+out.end;
    for (int i=0;i<2;i++) result=result*31+out.pair[i].value+out.pair[i].tag+out.pair[i].bias;
    return result;
}
U variadic(U k){
    Record r=records[k&1];
    return collect(k,r.pair[0],r.text,r,3.5,r.pair[1],r.op,7UL,9UL,11UL,13UL);
}
'''
VARIADIC = b'''
typedef __builtin_va_list Args;
typedef U (*Callback)(U);
static __attribute__((noinline)) U consume(Args args,U k){
    const unsigned char *p=__builtin_va_arg(args,const unsigned char *);
    Record r=__builtin_va_arg(args,Record);
    double d=__builtin_va_arg(args,double);
    Small s=__builtin_va_arg(args,Small);
    Callback f=__builtin_va_arg(args,Callback);
    U value=f(s.value+k)+r.pair[k&1].bias+(U)d+p[k%5];
    for(int i=0;i<4;i++) value=value*17+__builtin_va_arg(args,U);
    return value;
}
U collect(U k, ...){
    Args original,copy;
    __builtin_va_start(original,k);
    Small first=__builtin_va_arg(original,Small);
    __builtin_va_copy(copy,original);
    U a=consume(original,k);
    U b=consume(copy,k+1);
    __builtin_va_end(copy);
    __builtin_va_end(original);
    return first.value+a*13+b;
}
'''


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='arm64-aggregate-') as folder:
        tmp = Path(folder)
        lower = fx['lower_driver'](tmp)
        runtime = compile_unit(runpy.run_path(str(Path(__file__).with_name("arm64-memory.py")))["REFERENCE"])
        probes = [f'mov x0,#{k}; bl {fn}; cmp x0,#0; fmov d0,x0'
                  for k in (0, 1, 2, 3, 4, 5, 6, 11, 37, 127, 254, 511)
                  for fn in ('query','variadic')]
        main, _ = fx['observations'](probes, '\n.text\n', '')
        for opt in ('-O0', '-O2', '-Oz'):
            data, maker, client, va = [compile_unit(HEADER+body, opt) for body in (DATA, MAKER, CLIENT, VARIADIC)]
            assert b':got:records' in client and b'blr\t' in maker and b'bl\tconsume' in va
            units['verify'](tmp, lower, [main, client, maker, data, va], probes, reference=[runtime])
