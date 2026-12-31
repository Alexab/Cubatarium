"""Measure only caller-owned synthetic log directories, before and after the change."""
import hashlib
import json
from pathlib import Path
import re
import shutil
import subprocess
import sys

root = Path(__file__).resolve().parents[3]
base = root / 'build/desktop-msvc'
spec = json.loads((Path(__file__).parents[1] / 'S4_02_A09_PRUNE_2026_12_13.json').read_text())
work = Path(spec['artifacts'])
cpp = Path(__file__).with_suffix('.cpp')
adapter = root / 'src/App/Platform/Log.cpp'


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def execute(stage):
    folder = work / stage
    folder.mkdir()
    shutil.copyfile(work / 'before.cpp' if stage == 'before' else adapter, folder / 'adapter.cpp')
    cache = (base / 'CMakeCache.txt').read_text(encoding='utf-8-sig')
    vs = Path(re.search(r'CMAKE_GENERATOR_INSTANCE:INTERNAL=(.*)', cache)[1])
    dev = vs / 'Common7/Tools/VsDevCmd.bat'
    glog = base / '_deps/cubatarium_glog-src/src'
    inc = [folder, base / 'generated/json-headers', root / 'src', base / '_deps/cubatarium_glog-build',
           glog, glog / 'windows', base / 'vcpkg_installed/x64-windows-static/include']
    opts = ['/std:c++17 /MT /O2 /EHsc /utf-8 /bigobj /Zc:__cplusplus /DNDEBUG /DWIN32 /D_WINDOWS',
            '/DGLOG_USE_GLOG_EXPORT /DGLOG_NO_ABBREVIATED_SEVERITIES /DCUBATARIUM_JSON_LEXER_OVERRIDES',
            *[f'/I"{p}"' for p in inc], '/Fe:prune.exe', f'"{cpp}"',
            *[f'"{spec["inputs"][i]["path"]}"' for i in [4, 2]], 'dbghelp.lib user32.lib advapi32.lib']
    (folder / 'test.rsp').write_text('\n'.join(opts))
    (folder / 'test.cmd').write_text(f'@call "{dev}" -arch=x64 -host_arch=x64\n@if errorlevel 1 exit /b 1\ncl @test.rsp\n')
    for command, name in [(['cmd.exe','/d','/c','test.cmd'], 'build'), ([folder/'prune.exe'], 'run')]:
        with (folder / (name+'.log')).open('xb') as log:
            subprocess.run(command, cwd=folder, stdout=log, stderr=subprocess.STDOUT,
                           timeout=spec['timeout_seconds'][0], check=True)
    print((folder / 'run.log').read_text())


def read(path):
    return json.loads(path.read_text(encoding='utf-8-sig'))


def checked(row):
    file = Path(row['path'])
    assert digest(file) == row['sha256'], file
    return file


def verify():
    import a09_text
    bind = read(Path(__file__).parents[1] / 'S4_02_A09_PRUNE_TEXT_RECHECK_2026_12_13.json')
    for item in [*spec['inputs'],spec['prior'], *[bind[k] for k in ('old','reader','fixture','adapter','provenance','failed')]]:
        checked(item)
    assert read(checked(spec['prior']))['head'] == spec['head']
    proof = read(checked(bind['provenance']))
    assert proof['source']['sha256'] == bind['source'] and proof['config'] == 'Release'
    assert proof['exe_sha256'] == digest(root / 'bin/Cubatarium.exe')
    assert proof['command'] == 'cmake --build build/desktop-msvc --config Release --target Cubatarium --parallel 8'.split()
    assert a09_text.spec == read(checked(bind['old']))
    assert Path(a09_text.__file__) == checked(bind['reader'])
    assert a09_text.spec['inputs'][7]['sha256'] == digest(work / 'before.cpp')
    assert a09_text.spec['inputs'][7]['path'] == str(adapter) == bind['adapter']['path']
    assert read(work / 'text.outcome.json')['code'] == 1
    assert digest(work / 'text.log') == read(work / 'text.outcome.json')['log']['sha256']
    assert (work / 'text.log').read_text().splitlines()[0] == bind['folder']
    a09_text.spec['inputs'][7] = bind['adapter']
    a09_text.spec['source'] = bind['source']
    a09_text.work = work / 'text-recheck'
    a09_text.work.mkdir(exist_ok=True)
    a09_text.verify(Path(bind['folder']))
    files = [work / 'text-recheck/verification.json', work / 'text.outcome.json',
             base / 'Release/log_allocation_lifecycle_test.exe']
    tests = {}
    for case in ('desktop','tests','normal','cold-directory','cold-banner','source-profile','resources'):
        path = work / (case+'.outcome.json')
        outcome = read(path)
        assert outcome['code'] == 0
        files.extend([path,checked(outcome['log'])])
        if case in ('desktop','tests'):
            continue
        report = work / case / 'report.json'
        files.append(report)
        data = read(report)
        assert data['status'] == 'PASS'
        if case.startswith('cold'):
            assert all(data[k] for k in ('restored','injected','delivered','retired','recovered','stopped'))
        else:
            assert data['failed_cases'] == 0
        tests[case] = len(data.get('cases',data.get('refusal_cases',[1])))
    before, after = [read(work / stage / 'report.json') for stage in ('before','after')]
    expected = [('size',n) for n in (0,49,50,51,128,1024)] + [('mixed',1),('tie',70),('long',128)]
    for stage, rows, src in [('before',before,work/'before.cpp'),('after',after,adapter)]:
        path = work / stage
        assert digest(path / 'adapter.cpp') == digest(src)
        files.extend(path / name for name in ('adapter.cpp','report.json','prune.exe','run.log','build.log','test.rsp'))
        assert [(row['kind'],row['count']) for row in rows] == expected
        assert all(row['kept'] == min(row['count'],50) and row['live']==row['blocks']==0 for row in rows)
    assert before[5]['peak'] > before[4]['peak'] > before[3]['peak']
    assert after[3]['peak'] == after[4]['peak'] == after[5]['peak'] < before[3]['peak']
    assert after[-1]['peak'] < before[-1]['peak']
    code = adapter.read_text().split('void PruneOldLogs()',1)[1].split('void FlushLogsHard()',1)[0]
    for token in ('kMaxFiles = 50;', 'std::array<Candidate, kMaxFiles + 1>', 'entries[count] = {modified, path};',
                  'std::push_heap(', 'std::pop_heap(', 'if (count > kMaxFiles)', 'entries[count] = {};'):
        assert token in code
    # MSVC path copy from native text. Seven wide chars fit inline.
    def wide(length):
        n = 2*((length | 7)+1)
        return 0 if length <= 7 else n + (39 if n >= 4096 else 0)
    assert wide(7)==0 and wide(8)==32 and wide(2039)==4080 and wide(2040)==4135
    for row in after:
        if row['count'] >= 50:
            units = len('isolated_log_fixture/') + (108 if row['kind']=='long' else 6) + len('10000.log')
            assert row['peak'] >= 50*wide(units)
    result = dict(status='PASS_A09_PRUNE', result=dict(before=before,after=after,tests=tests,
        text_launches=15, text_widths=5, retained_slots=50, incoming_slots=1,
        path_upper='For L native path units, each copied candidate has zero heap through 7, otherwise n=2*((L|7)+1) plus 39 if n>=4096. Check representability before multiplication. At most 51 live candidate buffers. Heap rearrangements move ownership.',
        lifetime='LogsDirectory owns the root. Iterator lends one path. Extension and conditional filename and selector paths are iteration-local. Heap holds 50 paths between steps. Any rejected or evicted path retires before advance. All candidates retire before conversion to the adapter directory string. No term scales with total entry count except work.'),
        files={str(f):digest(f) for f in files})
    dest = work / 'verification.json'
    if dest.exists():
        assert read(dest) == result
    else:
        with dest.open('x') as out:
            json.dump(result,out,indent=2)
    print(result['status'],tests)


if __name__ == '__main__':
    if sys.argv[1:] == ['--verify']:
        verify()
    else:
        assert sys.argv[1:] in (['--before'], ['--after'])
        execute(sys.argv[1][2:])
