"""Run the SDK include graph from outside the source tree."""
import os
from pathlib import Path
import subprocess
import tempfile

sdk = Path(__file__).resolve().parents[3]
with tempfile.TemporaryDirectory(prefix='nasm-sdk-') as tmp:
    root = Path(tmp)
    source = root / 'src/sub/main.asm'
    source.parent.mkdir(parents=True)
    headers = root / 'include'
    headers.mkdir()
    image = root / 'main.zx'
    command = [sdk / 'build/ziran-compile', 'build', source, '--target', 'zx', '-o', image]
    env = dict(os.environ, ZIRAN_ROOT=str(sdk))
    source.write_text('%include "abi.inc"\nsection .text\nglobal main\nmain: answer\nret\n')
    (headers / 'abi.inc').write_text('%include "src/defs.inc"\n%macro answer 0\nmov eax, VALUE\n%endmacro\n')
    (root / 'src/defs.inc').write_text('%include "num.inc"\n')
    number = root / 'src/num.inc'
    for value in (42, 77):
        number.write_text(f'%define VALUE {value}\n')
        subprocess.run(command, cwd=sdk, env=env, check=True)
        result = subprocess.run([sdk / 'build/ziran-run', image], cwd=sdk, env=env)
        assert result.returncode == value, result
    number.write_text('%assign MODE 0644o\n%if MODE == 0o644 && 0644 == 644\n'
                      '%define VALUE (MODE - 0x1_80)\n%else\n%error invalid mode\n%endif\n')
    subprocess.run(command, cwd=sdk, env=env, check=True)
    subprocess.run([sdk / 'spec/zx-spec/build/zx01-check', image], cwd=sdk, env=env, check=True)
    result = subprocess.run([sdk / 'build/ziran-run', image], cwd=sdk, env=env)
    assert result.returncode == 36, result
    number.write_text('%define VALUE 08o\n')
    result = subprocess.run(command, cwd=sdk, env=env, capture_output=True)
    assert result.returncode and b'08o' in result.stderr, result
    number.unlink()
    result = subprocess.run(command, cwd=sdk, env=env, capture_output=True)
    assert result.returncode and b'num.inc' in result.stderr, result
    number.write_text('%include "num.inc"\n')
    result = subprocess.run(command, cwd=sdk, env=env, capture_output=True)
    assert result.returncode and b'nesting limit' in result.stderr, result
