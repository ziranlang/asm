"""Select mixed variadic types with Clang's own AArch64 jump tables."""
from pathlib import Path
import runpy
import tempfile

agg = runpy.run_path(str(Path(__file__).with_name('arm64-aggregate.py')))
units, fx, compile_unit = agg['units'], agg['fx'], agg['compile_unit']
HEADER = agg['HEADER'] + b'''
typedef unsigned __int128 Wide;
typedef U (*Fn)(U);
typedef struct { double x,y,z; } Triple;
extern U scan(const unsigned char *kinds, ...);
'''
SCAN = b'''
U scan(const unsigned char *kinds, ...) {
    __builtin_va_list args;
    __builtin_va_start(args,kinds);
    U value=17;
    while (*kinds) {
        value*=19;
        switch (*kinds++) {
        case 1: value+=__builtin_va_arg(args,U); break;
        case 2: value^=__builtin_va_arg(args,int); break;
        case 3: { Small s=__builtin_va_arg(args,Small); value+=s.tag+s.value+s.bias; break; }
        case 4: value-=*__builtin_va_arg(args,const unsigned char *); break;
        case 5: value+=(long)__builtin_va_arg(args,double); break;
        case 6: { Wide x=__builtin_va_arg(args,Wide); value^=(U)x+(U)(x>>64); break; }
        case 7: { Record r=__builtin_va_arg(args,Record); value+=r.head+r.pair[0].value+r.end; break; }
        case 8: value=__builtin_va_arg(args,Fn)(value); break;
        case 9: { Triple v=__builtin_va_arg(args,Triple); value+=(long)(v.x+2*v.y+3*v.z); break; }
        default: value=0;
        }
    }
    __builtin_va_end(args);
    return value;
}
'''
CALLER = b'''
U query(U k){
    Record r=records[k&1];
    Triple t={(double)(int)k,7.5,-13.};
    Wide w=((Wide)(k+123)<<64)|r.pair[0].value;
    static const unsigned char first[]={2,6,4,3,9,5,8,7,1,9,9,6,0};
    static const unsigned char second[]={7,8,3,1,4,6,2,5,5,9,9,5,0};
    if(k&2) return scan(first,(int)k,w,r.text,r.pair[0],t,3.5,r.op,r,k,t,t,w);
    return scan(second,r,r.op,r.pair[1],k,r.text,w,(int)k,9.,11.,t,t,-17.);
}
'''


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='arm64-va-switch-') as folder:
        tmp = Path(folder)
        lower = fx['lower_driver'](tmp)
        runtime = compile_unit(runpy.run_path(str(Path(__file__).with_name('arm64-memory.py')))['REFERENCE'])
        probes = [f'mov x0,#{k}; bl query; cmp x0,#0; fmov d0,x0' for k in range(16)]
        main, _ = fx['observations'](probes, '\n.text\n', '')
        for flags in (('-O0',), ('-O2',), ('-Oz', '-mstrict-align')):
            data, caller, scan = [compile_unit(HEADER+src, *flags) for src in (agg['DATA'], CALLER, SCAN)]
            if '-Oz' in flags and (b'.LJTI' not in scan or b'\tbr\t' not in scan):
                raise RuntimeError(f'missing Clang switch table at {flags}')
            units['verify'](tmp, lower, [main, caller, data, scan], probes, reference=[runtime])
