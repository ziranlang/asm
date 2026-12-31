"""Consistent conditional branches and speculation barriers in user mode."""
from pathlib import Path
import runpy
import tempfile

fx = runpy.run_path(str(Path(__file__).with_name('arm64-fp-extra.py')))
fx['CLANG'].append('-march=armv8.9-a')


def workload():
    probes = []
    # Pack fall-through bits. All 18 spellings see the same incoming NZCV.
    conditions = 'eq ne cs hs cc lo mi pl vs vc hi ls ge lt gt le al nv'.split()
    for flags in range(16):
        lines = [f'mov x3,#{flags << 28}', 'msr nzcv,x3', 'mov x4,#0']
        for i, cc in enumerate(conditions):
            lines.extend([f'bc.{cc} 2f', f'orr x4,x4,#{1 << i}', '2:'])
        probes.append('; '.join(lines + ['fmov d0,x4']))
    probes.append('mov x3,#5; 3: subs x3,x3,#1; bc.ne 3b; fmov d0,x3')
    for barrier in ('sb', 'ssbb', 'pssbb', 'csdb', 'clrbhb', 'dsb #0', 'dsb #4'):
        probes.append('sub sp,sp,#16; mov x3,#77; str x3,[sp]; cmp x3,#78; '
                      f'ldxr x4,[sp]; {barrier}; add x4,x4,#1; stxr w5,x4,[sp]; '
                      'ldr x6,[sp]; fmov d0,x5; ins v0.d[1],x6; add sp,sp,#16')
    source, probes = fx['observations'](probes, '\n.text\n', '')
    return source.replace(b'.arch armv8-a\n', b'.arch armv8.9-a\n'), probes


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='arm64-hbc-') as folder:
        tmp = Path(folder)
        lower = fx['lower_driver'](tmp)
        fx['reject_forms'](lower, [
            'bc main', 'bceq main', 'bc.zz main', 'bc.eq x1,main', 'sb sy', 'ssbb #1',
            'pssbb sy', 'csdb sy', 'clrbhb #1'], '')
        fx['verify'](tmp, True, lower, *workload())
