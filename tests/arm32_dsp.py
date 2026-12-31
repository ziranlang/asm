"""Check ARM and Thumb DSP products, byte lanes and APSR flags against QEMU."""
from pathlib import Path
from subprocess import run
from tempfile import TemporaryDirectory

from arm32 import BUILD, HERE, START

MASK = 0xffffffff
BAD = ('pkhbt r0,r1', 'pkhtb r0,r1,pc', 'pkhbt r0,r1,r2,lsl #32',
       'pkhtb r0,r1,r2,asr #0', 'pkhtb r0,r1,r2,asr #33', 'pkhbt r0,r1,r2,asr #8',
       'pkhtb r0,r1,r2,lsl #1', 'pkhbt r0,r1,r2,lsl r3', 'pkhtbs r0,r1,r2',
       '.thumb; pkhbt sp,r1,r2', 'pkhtb r0,r1,r2,asr',
       'smmul r0,r1', 'smmulr r0,r1,r2,r3', 'smmls r0,r1,r2', 'smmlar r0,r1,r2,pc',
       'smmlss r0,r1,r2,r3', 'umaal r0,r0,r1,r2', 'umaals r0,r1,r2,r3',
       '.thumb; smmla r0,r1,sp,r2', 'umaal r0,r1,r2,#1',
       'uxtab r0,r1', 'uxtah r0,r1,#1', 'sxtab r0,r1,r2,ror #1',
       'uxtab r0,r1,r2,ror #32', 'uxtab r0,r1,r2,lsl #8', 'uxtab16 r1,r0,pc',
       'sxtah r0,r1,r2,ror r3', 'uxtabs r0,r1,r2', 'smulbt r0,r1,r2,r3',
       'smlabb r1,r2,r3', 'smlatt r1,pc,r2,r3', 'smlalbt r0,r0,r1,r2',
       'smlabbs r0,r1,r2,r3', 'mrs pc,apsr', 'msr apsr_nzcvq,#1', 'mrs r0,cpsr',
       'msr cpsr,r1', 'smulwt r1,r2,r3,r4', '.thumb; sxtab r0,sp,r1',
       'ssat r0,#0,r1', 'ssat r0,#33,r1', 'usat r0,#32,r1', 'usat16 r0,#16,r1',
       'ssat16 r0,#17,r1', 'ssat16 r0,#8,r1,lsl #1', 'ssat r0,#5,r1,asr #0',
       'usat r0,#7,r1,lsr #1', 'usat r0,#8,r1,lsl #32', 'qadd r0,r1,pc',
       'qdsub r0,r1,#2', 'qdadd r0,r1,r2,lsl #1', '.thumb; usat r0,#8,r1,asr #32')


def signed(n, width):
    value = n & ((1 << width) - 1)
    return value - (1 << width) if value & (1 << (width - 1)) else value


def load(r, n):
    return [f'movw {r},#{n & 65535}', f'movt {r},#{(n >> 16) & 65535}']


def saturation():
    def clamp(value, bits=32, sign=True):
        limit = 1 << (bits - sign)
        return min(limit - 1, max(-limit if sign else 0, value))

    for op in ('qadd', 'qsub', 'qdadd', 'qdsub'):
        for x, y in ((-7, 3), (0x7fffffff, 1), (-0x80000000, 1), (-1, 0x40000000),
                     (0x20000000, -0x60000000), (-0x80000000, -0x80000000)):
            b = y * (2 if op[1] == 'd' else 1)
            raw = x - clamp(b) if 'sub' in op else x + clamp(b)
            limited = b != clamp(b) or raw != clamp(raw)
            yield (load('r1', x) + load('r2', y), f'{op} r2,r1,r2', {'r2': clamp(raw)},
                   0x90, 0x98 if limited else 0x90)
    for op in ('ssat', 'usat', 'ssat16', 'usat16'):
        sign, pair = op[0] == 's', op.endswith('16')
        width = 16 if pair else 32
        for bits in (int(sign), 8, width - 1 + sign):
            for value in (0x80007fff, 0xff80007f, 0x100, 0xf0000001):
                for shift in (('',) if pair else ('', ',lsl #3', ',asr #15', ',asr #31')):
                    source = signed(value, 32)
                    if shift:
                        count = int(shift.split('#')[1])
                        source = source >> count if 'asr' in shift else signed(value << count, 32)
                    result, flags = 0, 0x60
                    for offset in range(0, 32, width):
                        lane = signed(source >> offset, width)
                        clipped = clamp(lane, bits, sign)
                        if clipped != lane:
                            flags |= 8
                        result |= (clipped & ((1 << width) - 1)) << offset
                    yield load('r1', value), f'{op} r1,#{bits},r1{shift}', {'r1': result}, 0x60, flags
    # A later in-range operation must not clear the first operation's Q.
    yield (load('r1', 0x7fffffff) + load('r2', 1), 'qadd r1,r1,r2\nusat r2,#8,r2',
           {'r1': 0x7fffffff, 'r2': 1}, 0x90, 0x98)


def high_products():
    for x, y, acc in ((-1, -0x80000000, -1), (1, -0x80000000, 0),
                      (-0x80000000, -0x80000000, 0x7fffffff), (-1, -1, 1),
                      (0x7fffffff, -123456789, -0x80000000)):
        init = load('r1', x) + load('r2', y) + load('r3', acc)
        for op, value in (('smmul', x*y), ('smmla', (acc << 32) + x*y),
                          ('smmls', (acc << 32) - x*y)):
            dst, args = ('r1', 'r1,r1,r2') if op == 'smmul' else ('r3', 'r3,r1,r2,r3')
            for suffix, bias in (('', 0), ('r', 1 << 31)):
                yield init, f'{op}{suffix} {args}', {dst: (value + bias) >> 32}, 0xb8, 0xb8
        total = (x & MASK) * (y & MASK) + (x & MASK) + (y & MASK)
        yield init, 'umaal r1,r2,r2,r1', {'r1': total, 'r2': total >> 32}, 0x90, 0x90


def packing():
    x = 0x1234abcd
    for y in (0x87654321, 0x76543210):
        init = load('r1', x) + load('r2', y)
        for op, kind, shifts in (('pkhbt', 'lsl', (None, 0, 1, 16, 31)),
                                 ('pkhtb', 'asr', (None, 1, 16, 29, 32))):
            for shift in shifts:
                suffix = '' if shift is None else f',{kind} #{shift}'
                if kind == 'lsl':
                    value = (x & 65535) | ((y << (shift or 0)) & 0xffff0000)
                else:
                    value = (x & 0xffff0000) | ((signed(y, 32) >> (shift or 0)) & 65535)
                yield init, f'{op} r2,r1,r2{suffix}', {'r2': value}, 0xb8, 0xb8


def cases():
    yield from packing()
    yield from high_products()
    yield from saturation()
    source, base = 0x82fe7fc1, 0xf00ffff9
    for sign in ('s', 'u'):
        for form in ('tab', 'tah', 'tab16', 'tb16'):
            op = sign + 'x' + form
            for rot in (0, 8, 16, 24):
                y = ((source >> rot) | (source << (32 - rot))) & MASK
                width = 16 if form == 'tah' else 8
                def lane(i):
                    n = y >> i
                    v = signed(n, width) if sign == 's' else n & ((1 << width) - 1)
                    return v + (base >> i if 'a' in form else 0)
                expected = lane(0)
                if form.endswith('16'):
                    expected = (expected & 65535) | ((lane(16) & 65535) << 16)
                operands = 'r1,r2' if 'a' in form else 'r2'
                suffix = f',ror #{rot}' if rot else ''
                for dest in ('r1', 'r2'):
                    yield (load('r1', base) + load('r2', source), f'{op} {dest},{operands}{suffix}',
                           {dest: expected}, 0xb0, 0xb0)
    for op in ('smul', 'smla', 'smlal', 'smulw', 'smlaw'):
        for hi in (('',) if op.endswith('w') else ('b', 't')):
            for lo in ('b', 't'):
                for x, y, acc, flags in ((0x8001fffd, 0x7fff0023, 4, 0xa0),
                                         (0x7fffffff, 0x8000fffe, 0x7fffffff, 0x30),
                                         (0x7fffffff, 0x00028000, 0x80000000, 0x40),
                                         (0xffffffff, 0x10001, 0, 0xf8)):
                    product = signed(y >> (16 if lo == 't' else 0), 16)
                    if op.endswith('w'):
                        product = (product * signed(x, 32)) >> 16
                    else:
                        product *= signed(x >> (16 if hi == 't' else 0), 16)
                    init = load('r1', x) + load('r2', y) + load('r3', acc)
                    result_flags = flags
                    if op == 'smlal':
                        result = product + (x << 32) + acc
                        args, expected = 'r3,r1,r1,r2', {'r3': result, 'r1': result >> 32}
                    elif op.startswith('smla'):
                        result = product + signed(acc, 32)
                        if result != signed(result, 32):
                            result_flags |= 8
                        args, expected = 'r3,r1,r2,r3', {'r3': result}
                    else:
                        args, expected = 'r1,r1,r2', {'r1': product}
                    yield init, f'{op}{hi}{lo} {args}', expected, flags, result_flags


def assembly(mode, rows):
    lines = ['.syntax unified', '.arch armv7-a', '.text', '.' + mode]
    if mode == 'thumb':
        lines.append('.thumb_func')
    lines += ['.global main', 'main:']
    for index, (init, operation, expected, before, after) in enumerate(rows, 1):
        lines += init + load('r10', before << 24)
        lines += ['msr APSR_nzcvq,r10', operation, 'mrs r9,APSR', 'lsr r9,r9,#27']
        lines += [f'movw r0,#{index}']
        for reg, n in {**expected, 'r9': after >> 3}.items():
            lines += load('r8', n) + [f'cmp {reg},r8', 'bne .Lbad']
    return '\n'.join(lines + ['movw r0,#73', '.Lbad:', 'bx lr', '']).encode()


def check(tmp, lowerer):
    run(['clang-19', '--target=armv7-linux-gnueabi', '-x', 'assembler', '-c', '-',
         '-o', tmp / 'start.o'], input=START, check=True)
    tests = list(cases())
    for invalid in BAD:
        bad = run([lowerer], input=f'main: {invalid}; bx lr'.encode(), capture_output=True)
        assert bad.returncode == 1 and b'ARM line' in bad.stderr and not bad.stdout, invalid
    for mode in ('arm', 'thumb'):
        for i in range(0, len(tests), 8):
            rows = tests[i:i+8]
            src = tmp / f'{mode}-{i}.arm.s'
            obj, ref, host, image = (tmp / name for name in ('test.o', 'qemu', 'host', 'test.zx'))
            text = assembly(mode, rows)
            src.write_bytes(text)
            run(['clang-19', '--target=armv7-linux-gnueabi', '-c', src, '-o', obj], check=True)
            run(['ld.lld-19', '-m', 'armelf_linux_eabi', tmp / 'start.o', obj, '-o', ref], check=True)
            code = run([lowerer], input=text, stdout=-1, check=True).stdout
            run(['cc', '-std=c99', '-x', 'c', '-', '-o', host], input=code, check=True)
            run([BUILD / 'ziran-compile', 'build', src, '--target', 'zx', '-o', image],
                check=True, stdout=-1)
            src.unlink()
            run([BUILD.parent / 'spec/zx-spec/build/zx01-check', image], check=True, stdout=-1)
            for command in (['qemu-arm', ref], [host], [BUILD / 'ziran-run', image]):
                proc = run(command, capture_output=True, timeout=8)
                if (proc.returncode, proc.stdout, proc.stderr) != (73, b'', b''):
                    raise RuntimeError((mode, i, command, proc, rows[proc.returncode-1:proc.returncode]))
            image.unlink()
    print(f'{2*len(tests)} ARM/Thumb results and NZCVQ flags matched QEMU, host C99 and saved ZX; '
          f'{len(BAD)} invalid forms rejected')


if __name__ == '__main__':
    with TemporaryDirectory(prefix='arm32-dsp-') as folder:
        tmp = Path(folder)
        lowerer = tmp / 'lower'
        run(['cc', '-std=c99', '-Wall', '-Wextra', '-Werror', HERE / 'arm32.c', '-o', lowerer], check=True)
        check(tmp, lowerer)
