"""ARMv7 local monitor tests. QEMU compares values, so test ABA separately."""
from pathlib import Path
from tempfile import TemporaryDirectory
from arm32_vector import verify, HEADER, COMPILER, RUNNER, READER, run

SETUP = ('sub sp,sp,#16; mov r1,sp; add r4,r1,#8; mov r2,#17; mov r3,#42; '
         'str r2,[r1]; str r2,[r4]; str r3,[sp,#4]; ')
END = '; ldrb r2,[r1]; add r0,r0,r2; add sp,sp,#16'
CASES = {
    'no_load': 'strex r0,r3,[r1]',
    'clear': 'ldrex r2,[r1]; clrex; strex r0,r3,[r1]',
    'consumed': 'ldrex r2,[r1]; strex r0,r3,[r1]; strex r0,r2,[r1]',
    'replaced': 'ldrex r2,[r1]; ldrex r2,[r4]; strex r0,r3,[r1]',
    'wrong_base': 'ldrex r2,[r1]; strex r0,r3,[r4]; strex r0,r3,[r1]',
    'ordinary': 'ldrex r2,[r1]; strb r3,[r1,#3]; strex r0,r3,[r1]',
    'adjacent': 'ldrex r2,[r1]; str r2,[r1,#4]; strex r0,r3,[r1]',
    'flags': 'cmp r2,r2; ldrex r2,[r1]; strex r0,r3,[r1]; adc r0,r0,#0',
    'pair': 'ldrexd r6,r7,[r1]; strexd r0,r2,r3,[r1]; add r0,r0,r7',
    'implicit': 'ldrexd r6,[r1]; strexd r0,r6,[r1]; add r0,r0,r6',
    'base_alias': 'mov r5,r1; ldrex r5,[r5]; strex r0,r5,[r1]',
    'barriers': 'ldrex r2,[r1]; dmb; dsb; isb; isb sy; dsb #15; dmb #10; strex r0,r3,[r1]',
}
for suffix in ('b', 'h', ''):
    CASES['success_' + suffix] = f'ldrex{suffix} r2,[r1]; strex{suffix} r0,r3,[r1]; add r0,r0,r2'
for option in ('sy', 'st', 'ish', 'ishst', 'nsh', 'nshst', 'osh', 'oshst'):
    CASES[option] = f'ldrex r2,[r1]; dmb {option}; dsb {option}; strex r0,r3,[r1]'
BAD = ('ldrex r0,r1', 'ldrex r0,[pc]', 'strex r1,r0,[r1]', 'strex r1,r1,[r2]',
       'ldrexb r0,[r1,#1]', 'strexh r0,r1,[r2]!', 'ldrex r1,[r2],#4',
       'ldrexd r1,r2,[r3]', 'strexd r1,r0,r1,[r2]', 'ldrexd r0,r4,[r3]',
       'clrex #1', 'clrexeq', 'dmb ishld', 'dsb #0', 'isb #1', 'isb ish', 'dmb sy,st',
       'ldrexs r0,[r1]', 'ldrex r0,[r1,#4]', 'ldaex r0,[r1]', 'stlex r0,r1,[r2]')


def policy():
    # Exact access width and overlapping writes, including unchanged bytes.
    local = ['str r2,[r1]', 'str r3,[r1]; str r2,[r1]', 'strb r2,[r1]',
             'vldr s0,[r1]; vstr s0,[r1]', 'vld1.8 {d0},[r1]; vst1.8 {d0},[r1]',
             'stm r1,{r2}', 'ldrexb r2,[r1]']
    with TemporaryDirectory(prefix='arm32-monitor-') as folder:
        src = Path(folder) / 'monitor.arm.s'
        image = src.with_suffix('.zx')
        for mode in ('arm', 'thumb'):
            header = HEADER.replace('.arm', '.' + mode)
            for step in local:
                src.write_text(header + SETUP + 'ldrex r2,[r1]; ' + step + '; strex r0,r3,[r1]' + END + '; bx lr\n')
                run(COMPILER, 'build', src, '-o', image, check=True)
                src.unlink()
                run(READER, image, check=True)
                assert run(RUNNER, image).returncode == 18, (mode, step)
                image.unlink()
            if mode == 'thumb':
                for op in ('ldrex r0,[r1,#1024]', 'ldrex r0,[r1,#2]', 'ldrex sp,[r1]',
                           'ldrexd r1,r1,[r2]', 'strex r2,r1,[r0,#-4]', 'strexeq r0,r1,[r2]'):
                    src.write_text(header + op + '\nbx lr\n')
                    assert run(COMPILER, 'build', src, '-o', image).returncode > 0 and not image.exists(), op
    print('14 exact monitor cases and', len(BAD) + 6, 'invalid forms passed')


if __name__ == '__main__':
    verify({name: SETUP + code + END for name, code in CASES.items()}, BAD, 'neon')
    policy()
