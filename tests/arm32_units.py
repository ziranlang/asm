"""Compare concatenated Clang units with individually assembled ARM ELF objects."""
from pathlib import Path
from subprocess import run
from tempfile import TemporaryDirectory

from arm32_compiler import BUILD, CLANG, HERE, START


def compile_unit(mode, source, *options):
    return run(CLANG + ['-m' + mode, '-O2', '-fPIC', '-ffreestanding', *options,
                        '-S', '-x', 'c', '-', '-o', '-'], input=source.encode(),
               check=True, stdout=-1).stdout


def verify(tmp, units, inputs):
    objects = []
    for i, text in enumerate(units):
        obj = tmp / f'unit{i}.o'
        run(CLANG + ['-x', 'assembler', '-c', '-', '-o', obj], input=text, check=True)
        objects.append(obj)
    ref = tmp / 'native'
    run(['ld.lld-19', '-m', 'armelf_linux_eabi', tmp / 'start.o', *objects, '-o', ref], check=True)
    return verify_linked(tmp, units, inputs, ref)


def verify_linked(tmp, units, inputs, ref):
    host = tmp / 'host'
    source = b'\n'.join(units)
    c = run([tmp / 'lower'], input=source, check=True, stdout=-1).stdout
    run(['cc', '-std=c99', '-O2', '-x', 'c', '-', '-o', host], input=c, check=True)
    commands = [[host]]
    for suffix, data in (('arm.s', source), ('c', c)):
        src, image = tmp / ('units.' + suffix), tmp / (suffix + '.zx')
        src.write_bytes(data)
        run([BUILD / 'ziran-compile', 'build', src, '--target', 'zx', '-o', image],
            check=True, stdout=-1)
        src.unlink()
        run([BUILD.parent / 'spec/zx-spec/build/zx01-check', image], check=True, stdout=-1)
        commands.append([BUILD / 'ziran-run', image])
    for x in inputs:
        args = dict(input=bytes([x]), capture_output=True, timeout=5)
        expected = run(['qemu-arm', ref], **args)
        assert expected.returncode >= 0 and not expected.stderr, expected
        for command in commands:
            result = run(command, **args)
            assert (result.returncode, result.stdout, result.stderr) == (
                expected.returncode, expected.stdout, b''), (x, expected, result)
    return len(inputs)


def worker(mode, name, seed):
    text = compile_unit(mode, f'''
static volatile unsigned state={seed};
__attribute__((noinline)) static unsigned step(unsigned x) {{return state+=x;}}
unsigned (*{name}_step)(unsigned)=step;
unsigned *{name}_state=(unsigned*)&state;
unsigned {name}(unsigned x){{return step(x)+state;}}
''')
    assert all(t in text for t in (b'\nstep:', b'\nstate:', b'.Lfunc_end0:', b'.LCPI1_0:'))
    return text


def private_units(tmp):
    main = compile_unit('thumb', '''
extern int getchar(void);
extern unsigned left(unsigned),right(unsigned),(*left_step)(unsigned),(*right_step)(unsigned);
extern unsigned *left_state,*right_state;
unsigned state=31;
unsigned step(unsigned x){return state-x;}
int main(void){unsigned x=getchar();unsigned v=left(x)+right(x+1);
    v+=left_step(x+5);v+=right_step(x*3);return v+*left_state-*right_state+step(x);}
''')
    left, right = worker('arm', 'left', 5), worker('thumb', 'right', 89)
    count = sum(verify(tmp, order, range(12)) for order in
                ([main, left, right], [right, left, main], [left, main, right]))
    local = b'''.file "local.s"
.syntax unified
.arm
.global FUNC
.type FUNC,%function
FUNC:
    b 1f
    .file 1 "debug.s"
1:  add r0,r0,#VALUE
    b .Lend
1:  mov r0,#0
.Lend: bx lr
'''
    caller = compile_unit('arm', 'extern int left(int),right(int),getchar(void);'
                          'int main(void){return left(getchar())+right(3);}')
    return count + verify(tmp, [caller, local.replace(b'FUNC', b'left').replace(b'VALUE', b'9'),
                                local.replace(b'FUNC', b'right').replace(b'VALUE', b'55')], range(4))


def aliases(tmp):
    caller = compile_unit('arm', '''
extern int getchar(void), left(int), right(int), a, b;
int (*calls[])(int)={left,right};
int main(void){int x=getchar();int y=left(x);y+=right(x+3);
    y+=calls[x&1](y);return y+a-b;}
''')
    def provider(mode, name, data, seed):
        text = compile_unit(mode, f'''
static int state={seed};
static int step(int x){{return x+state++;}}
extern int {name}(int) __attribute__((alias("step")));
extern int {data} __attribute__((alias("state")));
''')
        assert b'.set ' + name.encode() in text
        return text
    left = provider('arm', 'left', 'a', 21)
    right = provider('thumb', 'right', 'b', 43)
    count = sum(verify(tmp, order, range(8)) for order in
                ([caller, left, right], [right, left, caller]))
    chain = b'''.file "chain.s"
.syntax unified
.thumb
.global entry
.thumb_set entry,middle
.set middle,inner
.thumb_func
inner: add r0,#17
    bx lr
'''
    caller = compile_unit('thumb', 'extern int entry(int),getchar(void);'
                          'int main(void){return entry(getchar());}')
    return count + verify(tmp, [caller, chain], range(4))


def weak_units(tmp):
    caller = compile_unit('thumb', '''
extern int getchar(void), query(int), again(int);
int main(void){int x=getchar();return query(x)+again(x+1)*3;}
''')
    source = '''
extern int maybe(int) __attribute__((weak));
extern int optional __attribute__((weak));
int (*slot)(int)=maybe;
int *address=&optional;
int query(int x){
    if(maybe)x=maybe(x);
    if(&optional)x+=optional;
    if(slot)x+=slot(3);
    if(address)x^=*address;
    return x;
}
'''
    query = compile_unit('arm', source)
    again = compile_unit('thumb', source.replace('query', 'again').replace('slot', 'slot2')
                         .replace('address', 'address2'))
    assert b'maybe(GOT_PREL)' in query and b'.weak\toptional' in again
    weak = [compile_unit(mode, f'''
__attribute__((weak)) int maybe(int x){{return x*{k};}}
__attribute__((weak)) int optional={k+4};
''') for mode, k in (('arm', 5), ('thumb', 17))]
    func = compile_unit('thumb', 'int maybe(int x){return x*13;}')
    data = compile_unit('arm', 'int optional=37;')
    count = 0
    for definitions in ([], [func], [data], [func, data], weak, weak[::-1],
                        [*weak, func, data], [data, func, *weak]):
        count += verify(tmp, [caller, query, again, *definitions], (0, 1, 7, 73, 255))
    for mode in ('arm', 'thumb'):
        branch = f'''.file "branch.s"
.syntax unified
.weak missing
.global main
.{mode}
{'.thumb_func' if mode == 'thumb' else ''}
main:
    push {{r4,lr}}
    mov r4,lr
    bl missing
    mov r0,#17
    cmp lr,r4
    beq done
    b missing
    mov r0,#73
done: pop {{r4,pc}}
'''
        count += verify(tmp, [branch.encode()], [0])
    return count


def commons(tmp):
    def tentative(mode, name, size, align, inc):
        code = compile_unit(mode, f'''
int shared[{size}] __attribute__((aligned({align})));
static int local[4];
int {name}(unsigned i){{local[i]+=shared[i];shared[i]+={inc};return local[i];}}
''', '-fcommon')
        assert b'.local\tlocal' in code and b'.comm\tshared' in code
        return code
    left = tentative('arm', 'left', 4, 64, 3)
    right = tentative('thumb', 'right', 2048, 8, 17)
    strong = compile_unit('arm', 'int shared[2048] __attribute__((aligned(64)))={7,8,9,10};')
    weak = compile_unit('thumb', '__attribute__((weak)) int shared[2048]={29,8,3,1};')
    main = compile_unit('thumb', '''
extern int left(unsigned),right(unsigned),getchar(void),shared[];
int *ref=shared;
int main(void){unsigned i=getchar()&3;int v=left(i);v+=right(i);v+=left(i);
    ref[2047]+=9;return v+shared[i]+ref[2047]+((unsigned)ref&63);}
''')
    count = 0
    for order in ([left, right], [right, left], [strong, left, right],
                  [right, left, strong], [weak, left, right], [right, left, weak]):
        count += verify(tmp, [main, *order], range(4))
    return count


def switches(tmp):
    caller = compile_unit('arm', '''
extern int first(int), second(int), getchar(void);
int (*callbacks[])(int)={first,second};
int main(void){int x=getchar();return callbacks[x&1](x);}
''')
    tables = []
    for mode, name, factor in (('arm', 'first', 3), ('thumb', 'second', 7)):
        cases = ''.join(f'case {i}:return (x*{factor+6*i})^{17*i};' for i in range(16))
        unit = compile_unit(mode, f'int {name}(int x){{switch(x>>1){{{cases}default:return 17;}}}}')
        assert b'.LJTI0_0:' in unit and b'.LBB0_3:' in unit
        tables.append(unit)
    return sum(verify(tmp, [caller, *order], range(36)) for order in (tables, tables[::-1]))


BAD = ('.file "a"; .local x; bl x; .file "b"; .global x; x: bx lr',
       '.local getchar; bl getchar', '.comm 1,8,8; bx lr',
       '.file "a"; .thumb; it eq; .file "b"; moveq r0,#1',
       '.comm a,8,3; bx lr', '.comm a,16384,8; .comm b,16384,8; bx lr',
       '.file "a"; .local x; .comm x,8,8; .file "b"; .word x; bx lr',
       '.weak x; .comm x,8,8; bx lr', '.global x; .lcomm x,8; bx lr',
       '.weak missing; .file "b"; bl missing',
       '.weak missing; .file "b"; .word missing; bx lr',
       '.global missing; bl missing', '.extern missing; .word missing; bx lr',
       '.file "a"; .set a,b; .file "b"; b: bx lr',
       '.set a,b; .set b,a; bx lr', '.thumb_set a,42; bx lr',
       '.file "a"; .globl a; .set a,b; .file "b"; .globl b; .set b,a; bx lr',
       '.file "a"; foo: bx lr; .file "b"; bl foo',
       '.file "a"; .Lx: bx lr; .file "b"; b .Lx',
       '.file "a"; b 1f; .file "b"; 1: bx lr',
       '.file "a"; 1: bx lr; .file "b"; b 1b',
       '.file "a"; x: bx lr; .file 1 "debug"; x: bx lr',
       '.file "a"; .global f; f: bx lr; .file "b"; f: bx lr; .globl f',
       '.local a; .global a; a: bx lr', '.weak a; .local a; a: bx lr',
       '.file "a"; .data; x: .word 3; .file "b"; .word x; bx lr')


if __name__ == '__main__':
    with TemporaryDirectory(prefix='arm32-units-') as folder:
        tmp = Path(folder)
        run(CLANG + ['-x', 'assembler', '-c', '-', '-o', tmp / 'start.o'], input=START, check=True)
        run(['cc', '-std=c99', '-Wall', '-Wextra', '-Werror', HERE / 'arm32.c',
             '-o', tmp / 'lower'], check=True)
        for text in BAD:
            result = run([tmp / 'lower'], input=text.encode(), capture_output=True)
            assert result.returncode == 1 and b'ARM line' in result.stderr and not result.stdout, text
        count = private_units(tmp) + aliases(tmp) + weak_units(tmp) + commons(tmp) + switches(tmp)
        print(f'{count} linked QEMU cases matched C99 and both saved ZX paths; {len(BAD)} rejections')
