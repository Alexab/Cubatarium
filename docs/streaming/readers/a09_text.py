"""Run serial logger configuration checks with a synthetic environment."""
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[3]
base = root / 'build/desktop-msvc'
spec = json.loads((Path(__file__).parents[1] / 'S4_02_A09_TEXT_2026_12_13.json').read_text())
work = Path(spec['artifacts'])
cpp = Path(__file__).with_suffix('.cpp')
cases = [('null', None, '', 0), ('short', 15, 'TEST_TMPDIR', 15),
         ('argv', 16, 'GOOGLE_LOG_DIR', 16), ('long', 63, 'GLOG_log_dir', 63),
         ('default', 16, 'GLOG_log_dir', 16)]
cases += [('width', n, 'GLOG_log_dir', n) for n in (4079, 4080, 4094, 4095, 4096)]


def digest(p):
    return hashlib.sha256(p.read_bytes()).hexdigest()


def build(folder):
    cache = (base / 'CMakeCache.txt').read_text(encoding='utf-8-sig')
    vs = Path(re.search(r'CMAKE_GENERATOR_INSTANCE:INTERNAL=(.*)', cache)[1])
    dev = vs / 'Common7/Tools/VsDevCmd.bat'
    glog = base / '_deps/cubatarium_glog-src/src'
    inc = [base / 'generated/json-headers', root / 'src', base / '_deps/cubatarium_glog-build',
           glog, glog / 'windows', base / 'vcpkg_installed/x64-windows-static/include']
    opts = ['/std:c++17 /MT /O2 /EHsc /utf-8 /bigobj /Zc:__cplusplus /DNDEBUG /DWIN32 /D_WINDOWS',
            '/DGLOG_USE_GLOG_EXPORT /DGLOG_NO_ABBREVIATED_SEVERITIES /DCUBATARIUM_JSON_LEXER_OVERRIDES',
            *[f'/I"{p}"' for p in inc], '/Fe:text.exe', f'"{cpp}"',
            *[f'"{spec["inputs"][i]["path"]}"' for i in [7, 8, 1]], 'dbghelp.lib user32.lib advapi32.lib']
    (folder / 'test.rsp').write_text('\n'.join(opts))
    (folder / 'test.cmd').write_text(f'@call "{dev}" -arch=x64 -host_arch=x64\n@if errorlevel 1 exit /b 1\ncl @test.rsp\n')
    with (folder / 'build.log').open('xb') as log:
        subprocess.run(['cmd.exe','/d','/c','test.cmd'], cwd=folder, stdout=log, stderr=subprocess.STDOUT,
                       timeout=spec['timeout_seconds'][0], check=True)


def profile(case):
    mode, user, key, size = case
    env = {k:v for k,v in os.environ.items() if not k.upper().startswith(('GLOG_', 'GOOGLE_'))
           and k.upper() not in ('USERNAME', 'TEST_TMPDIR', 'CUBATARIUM_LOG_DIR')}
    if user is not None:
        env['USERNAME'] = 'u' * user
    if key:
        env['TEST_TMPDIR'] = 'fallback'
        if key == 'GLOG_log_dir':
            env['GOOGLE_LOG_DIR'] = 'middle'
        env[key] = 'd' * size
    if mode == 'width':
        for name in ['log_link','logmailer','alsologtoemail','log_backtrace_at','vmodule']:
            env['GLOG_' + name] = 'x' * size
    return env


def run(folder):
    build(folder)
    for i, case in enumerate(cases):
        dest = folder / str(i)
        dest.mkdir()
        with (dest / 'run.log').open('xb') as log:
            result = subprocess.run([folder / 'text.exe', case[0]], cwd=dest, env=profile(case),
                                    stdout=log, stderr=subprocess.STDOUT, timeout=spec['timeout_seconds'][1])
        (dest / 'exit.txt').write_text(str(result.returncode))


def request(length):
    n = (length | 15) + 1
    return 0 if n <= 16 else n + (39 if n >= 4096 else 0)


def verify(folder):
    assert folder.parent == root / 'build' and folder.name.startswith('a09-')
    for item in [spec['prior'], *spec['inputs']]:
        assert digest(Path(item['path'])) == item['sha256']
    assert json.loads(Path(spec['prior']['path']).read_text())['head'] == spec['head']
    sys.path.insert(0, str(root / 'tools'))
    from engine_build_provenance import source_snapshot
    assert source_snapshot(root)['sha256'] == spec['source']
    rows = []
    files = [folder / p for p in ['test.rsp', 'test.cmd', 'build.log', 'text.exe']]
    for i, (mode, user, key, size) in enumerate(cases):
        dest = folder / str(i)
        files.extend(dest / p for p in ('run.log', 'exit.txt', 'report.json'))
        assert (dest / 'exit.txt').read_text() == '0', i
        row = json.loads((dest / 'report.json').read_text())
        rows.append(dict(mode=mode, **row))
        assert row['user_size'] == (12 if user is None else user)
        assert row['user_request'] == request(row['user_size'])
        assert row['old_request'] == request(size)
        assert row['other_flags'] == (5 if mode == 'width' else 0) * request(size)
        assert row['entry'] == row['other_flags'] + row['old_request']
        if mode == 'width':
            assert not row['phases']
            continue
        if mode == 'long':
            assert row['restored']
        assert row['first_length'] == (len(str(folder / 'logs')) if mode == 'default' else 37)
        assert row['selected_serial_upper'] == row['phases'][0]['serial_upper']
        previous = request(size)
        for phase, strings, length in zip(row['phases'], row['destinations'], (row['first_length'], 5, 16), strict=True):
            assert phase['user_once'] == row['user_request'] and phase['old'] == previous
            assert phase['directory'] == phase['shutdown'] == request(length)
            assert phase['serial_upper'] == 1400 + 24 * row['string_upper'] + row['user_request'] + previous
            cached = length + (mode == 'default' or length in (5, 16))
            assert phase['active'] == 248 + 24 + 32 + strings + request(cached) + request(length)
            previous = phase['shutdown']
    result = dict(status='PASS_A09_TEXT', folder=str(folder), inputs=digest(cpp),
                  result=dict(rows=rows, launches=15, widths=5, exact_restore=True),
                  files={str(f.relative_to(folder)): digest(f) for f in files})
    dest = work / 'verification.json'
    if dest.exists():
        assert json.loads(dest.read_text()) == result
    else:
        with dest.open('x') as out:
            json.dump(result, out, indent=2)
    print(result['status'], folder)


if __name__ == '__main__':
    if len(sys.argv) == 1:
        folder = Path(tempfile.mkdtemp(dir=root / 'build', prefix='a09-'))
        print(folder, flush=True)
        run(folder)
        if (work / 'verification.json').exists():
            work = folder
    else:
        assert sys.argv[1:] == ['--verify']
        folder = Path(json.loads((work / 'verification.json').read_text())['folder'])
    verify(folder)
