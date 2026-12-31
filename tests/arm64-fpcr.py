"""Compare FPCR modes, complete lanes, NZCV and sticky FPSR with AArch64."""
from pathlib import Path
import runpy
import signal
import tempfile

from portable import COMPILER, READER, RUNNER, run

fx = runpy.run_path(str(Path(__file__).with_name('arm64-fp-extra.py')))
checked = fx['checked']
FZ, DN = 1 << 24, 1 << 25
IOC, DZC, UFC, IDC = 1, 2, 8, 128


def workload():
    probes, expected = [], []
    data = ['.section .rodata', '.p2align 4']

    def case(code, flags, mode=FZ | DN):
        setup = f'mov x5,#{mode}; msr FPCR,x5; msr fpsr,xzr; '
        probes.extend([setup + code, 'mrs x5,fpsr; mrs x6,fpcr; fmov d0,x5; ins v0.d[1],x6'])
        expected.append((flags, mode))

    def load(reg, *values):
        lines = []
        for index, value in enumerate(values, 1):
            label = f'bits{len(data)}'
            data.append(f'{label}: .xword {value:#x}')
            lines.append(f'ldr {reg}{index},{label}')
        return '; '.join(lines) + '; '

    for r, fraction in [('s', 23), ('d', 52)]:
        sign = 1 << (31 if r == 's' else 63)
        normal = 1 << fraction
        inf = sign - normal
        one = inf // 2 - normal // 2
        half = one - normal
        nan = sign | inf | (normal // 2) | 123
        tiny = sign | 1

        def op(name, flags, *values, mode=FZ | DN):
            regs = ','.join(f'{r}{i}' for i in range(len(values)+1))
            case(load(r, *values) + f'{name} {regs}', flags, mode)

        for mode in (0, FZ, DN, FZ | DN):
            op('fadd', IDC if mode & FZ else 0, nan, tiny, mode=mode)
            op('fmul', UFC if mode & FZ else 0, sign | normal, half, mode=mode)
        op('fmul', UFC, normal, one-1)
        op('fmul', UFC, normal, normal)
        op('fmul', IOC | IDC, inf, tiny)
        op('fmadd', IDC, one, half, tiny)
        op('fmadd', UFC, normal, half, sign | normal)
        op('fsub', 0, normal, normal)
        op('fdiv', DZC | IDC, one, tiny)
        op('fdiv', UFC, normal, one + normal)
        op('fsqrt', IDC, tiny)
        op('frintx', IDC, tiny)
        op('fnmul', 0, nan, one)
        op('fminnm', IDC, nan, tiny)
        op('fmax', IOC, inf+7, one)
        op('fabs', 0, tiny)
        op('fneg', 0, nan)
        case(load(r, tiny) + f'fcmp {r}1,#0.0; fmov d0,xzr', IDC)
        case(load(r, tiny) + f'fcvtzs x5,{r}1; fmov d0,x5', IDC)
        case(load(r, tiny, one) + f'fmov {r}0,{r}1; fadd {r}0,{r}2,{r}2', 0)
    for value, flags in [(0x380fffffffffffff, UFC), (0xb800000000000000, UFC),
                         (0x8000000000000001, IDC), (0xfff0000000000001, IOC)]:
        case(load('d', value) + 'fcvt s0,d1', flags)
    case(load('s', 0xffc00001) + 'fcvt d0,s1', 0)
    data.append('lanes: .word 1,0xffc00023,0x7f800023,0x00800000')
    case('ldr q1,lanes; faddp v0.4s,v1.4s,v1.4s', IDC | IOC)
    case('ldr q1,lanes; fminnm v0.2s,v1.2s,v1.2s', IDC)
    case('ldr q1,lanes; fcmeq v0.4s,v1.4s,v1.4s', IDC | IOC)
    case('ldr q0,lanes; fmla v0.4s,v0.4s,v0.4s', IDC | IOC | 16)
    case('mov x5,#0x8000000; msr fpsr,x5; ' + load('d', 1, 1 << 52) +
         'fadd d0,d1,d1; fmul d0,d2,d2; msr fpcr,xzr', (1 << 27) | IDC | UFC)
    expected[-1] = (expected[-1][0], 0)
    return fx['observations'](probes, '\n'.join(data) + '\n.text\n', ''), expected


def unsupported(tmp):
    source, image = tmp / 'mode.aarch64.s', tmp / 'mode.zx'
    source.write_text('''.text
.global main
main:
 stp x29,x30,[sp,#-16]!
 bl getchar
 mov x1,#1
 lsl x1,x1,x0
 msr fpcr,x1
 mov w0,#0
 ldp x29,x30,[sp],#16
 ret
''')
    checked(COMPILER, 'build', source, '--target', 'zx', '-o', image)
    source.unlink()
    checked(READER, image)
    for bit in (22, 23, 24, 25):
        checked(RUNNER, image, data=bytes([bit]))
    for bit in (8, 19, 26):
        result = run(RUNNER, image, input=bytes([bit]))
        if result.returncode != -signal.SIGABRT:
            raise RuntimeError(f'FPCR bit {bit}: {result.returncode} {result.stderr!r}')


with tempfile.TemporaryDirectory(prefix='arm64-fpcr-') as folder:
    tmp = Path(folder)
    lower = fx['lower_driver'](tmp)
    fx['reject_forms'](lower, ['msr fpcr,w1', 'mrs w1,fpcr', 'msr fpcr,sp', 'msr fpcr,#1'], '')
    (source, probes), expectations = workload()
    fx['verify'](tmp, True, lower, source, probes)
    raw = checked('qemu-aarch64', tmp / 'native')
    for i, expected in enumerate(expectations):
        pair = tuple(int.from_bytes(raw[j:j+8], 'little') for j in (36*i+18, 36*i+27))
        if pair != expected:
            raise RuntimeError(f'{probes[2*i]}: {pair} != {expected}')
    unsupported(tmp)
    print(f'{len(expectations)} independent FPCR/FPSR checks and runtime mode rejection passed')
