"""Probe FPSCR writable bits, disabled traps and cumulative exception state."""
from pathlib import Path
from struct import iter_unpack
from subprocess import run
from tempfile import TemporaryDirectory

from arm32_abi import setup
from arm32_vfp import BUILD, CLANG, assembly

PROFILES = (
    ('.fpu neon-vfpv4', 0xfff7009f, ('cortex-a7', 'cortex-a8', 'cortex-a9', 'cortex-a15')),
    ('.cpu cortex-r5\n.fpu vfpv3-d16', 0xf7f7009f, ('cortex-r5f',)),
    ('.cpu cortex-r52\n.fpu neon-fp-armv8', 0xfff7009f, ('cortex-r52',)),
    ('.arch armv8.2-a\n.fpu neon-fp-armv8\n.arch_extension fp16', 0xffff009f, ('max',)),
)
INVALID = ('vmrs apsr,fpscr', 'vmsr fpscr,pc', 'vmrs pc,fpscr', 'vmrs r0,[fpscr]',
           'vmsr fpscr,r1!', 'vmrs r0,fpscr,r1')
ENABLES = 0x9f00


def probes(mask):
    for value in [1 << i for i in range(32)] + [0xffffffff, 0, ENABLES, 0x0008ff60]:
        yield value, 'vmrs R2,FPSCR\nvmov s0,r2', (0, 0, 0), value & mask
    one = 0x3f800000
    for a, b, flags in ((0, 0, 1), (one, 0, 2), (0x7f7fffff, 1, 0x14),
                        (1, 0x40000000, 0x18), (one, 0x40400000, 0x10)):
        for control in (0, ENABLES, 0xa0000000 | ENABLES | 0x80):
            yield control, 'vdiv.f32 s0,s2,s4', (0, a, b), (control & mask) | flags
    yield ENABLES | 0x1000000, 'vadd.f32 s0,s2,s4', (0, 1, one), 0x1000080
    # Accumulate DZC and IOC, clear just DZC, observe an exact operation,
    # clear all exceptions and then raise DZC again without any trap.
    steps = (('vdiv.f32 s0,s2,s4', 2), ('vdiv.f32 s0,s4,s4', 3),
             ('vmrs r2,fpscr\nbic r2,r2,#2\nvmsr FPSCR,R2', 1),
             ('vadd.f32 s0,s2,s4', 1), ('vmsr fpscr,r1', 0),
             ('vdiv.f32 s0,s2,s4', 2))
    ops = []
    for op, flags in steps:
        ops.append(op)
        yield ENABLES | 0x90400000, '\n'.join(ops), (0, one, 0), 0x90400000 | flags
    # Preserve QC where present while clearing overflow but retaining inexact.
    qc = 0x08000000 & mask
    for bit, expected in ((4, 0x10), (16, 4), (20, 0)):
        op = ('vdiv.f32 s0,s2,s4\nvmrs r2,fpscr\n'
              f'bic r2,r2,#{bit}\nvmsr fpscr,r2\nvadd.f32 s0,s2,s2')
        yield ENABLES | 0x08000000, op, (0, one, 1), qc | expected
    yield ENABLES | 0x81, ('vcmp.f32 s2,s4\nvmrs APSR_nzcv,FPSCR\n'
                          'mov r2,#0\nit gt\nmovgt r2,#1\nvmov s0,r2'), (0, one, 0), 0x20000081


def verify(tmp, mode, profile, mask, cpus):
    src, obj, ref, host, image = (tmp / n for n in ('control.arm.s', 'ref.o', 'ref', 'host', 'control.zx'))
    rows = list(probes(mask))
    for start in range(0, len(rows), 20):
        batch = rows[start:start+20]
        text = assembly(mode, [r[:3] for r in batch]).replace(b'.fpu neon-vfpv4', profile.encode())
        # R5F has scalar VFP but no NEON. Use the same scalar loads on every core.
        text = text.replace(b'vld1.64 {d0-d2},[r5]!', b'vldmia r5!,{d0-d2}')
        src.write_bytes(text)
        run([*CLANG, '-c', src, '-o', obj], check=True)
        run(['ld.lld-19', tmp/'start.o', obj, '-o', ref], check=True)
        code = run([tmp/'lower'], input=text, stdout=-1, check=True).stdout
        run(['cc', '-std=c99', '-x', 'c', '-', '-lm', '-o', host], input=code, check=True)
        run([BUILD/'ziran-compile', 'build', src, '-o', image], check=True, stdout=-1)
        src.unlink()
        run([BUILD.parent/'spec/zx-spec/build/zx01-check', image], check=True, stdout=-1)
        commands = [['qemu-arm', '-cpu', cpu, ref] for cpu in cpus] + [[host], [BUILD/'ziran-run', image]]
        expected = None
        for cmd in commands:
            raw = run(cmd, check=True, stdout=-1, timeout=10).stdout
            assert len(raw) == 12*len(batch)
            for i, (value, flags) in enumerate(iter_unpack('<QI', raw)):
                row = batch[i]
                assert flags == row[3], (mode, cmd, row, hex(flags))
                if row[1].startswith('vmrs R2,'):
                    assert value == flags
                if 'APSR_nzcv' in row[1]:
                    assert value == 1
            if expected is None:
                expected = raw
            assert raw == expected, (mode, cmd, start)
        image.unlink()
    print(mode, ','.join(cpus), len(rows), 'FPSCR and result checks passed')


if __name__ == '__main__':
    with TemporaryDirectory(prefix='arm32-control-') as folder:
        tmp = Path(folder)
        setup(tmp)
        for mode in ('arm', 'thumb'):
            for op in INVALID:
                text = f'.syntax unified\n.fpu neon-vfpv4\n.{mode}\nmain: {op}\nbx lr\n'.encode()
                bad = run([tmp/'lower'], input=text, capture_output=True)
                assert bad.returncode == 1 and not bad.stdout and b'ARM line' in bad.stderr, op
                assert run([*CLANG, '-x', 'assembler', '-c', '-', '-o', tmp/'bad.o'],
                           input=text, capture_output=True).returncode, op
            for profile in PROFILES:
                verify(tmp, mode, *profile)
