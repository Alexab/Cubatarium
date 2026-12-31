"""Paired Release replay of the archived LoadMerged caller, isolated from the game."""
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import tarfile

root = Path(__file__).resolve().parents[3]
base = root / 'build/desktop-msvc'
spec = json.loads((Path(__file__).parents[1] / 'S4_02_A09_MAIN_LOG_2026_12_13.json').read_text())
hist = base / 's4-prefab-composition-glog-sources'
observer = r'''{
    TraceCount=0;
    {observation::Scope scope(CheckEpoch(failure));try{operation();}catch(const std::bad_alloc &){threw=true;}}
    const auto s=observation::State;
    if(failure!=SIZE_MAX && (s.live || s.blocks)){
      std::fprintf(stderr,"retained %d %zu %zu %zu %zu %d %d\n",CurrentRoute,failure,s.live,s.blocks,s.refusals,int(threw),int(s.active));
      const auto image=reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
      for(size_t i=0;i<TraceCount;++i){
        const auto &row=TraceRows[i];if(!row.pointer)continue;
        std::fprintf(stderr,"request %zu",row.bytes);
        for(unsigned k=0;k<row.count;++k)std::fprintf(stderr," %llx",reinterpret_cast<uintptr_t>(row.frames[k])-image);
        std::fprintf(stderr,"\n");
      }
      std::fflush(stderr);std::_Exit(42);
    }
    return s;
}
'''


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def prepare(work):
    fixture = work / 'fixture'
    fixture.mkdir()
    with subprocess.Popen(['git', 'archive', '--format=tar', spec['archive'], 'src'],
                          cwd=root, stdout=subprocess.PIPE) as proc:
        with tarfile.open(fileobj=proc.stdout, mode='r|') as archive:
            for item in archive:
                if item.isfile():
                    dest = fixture / item.name
                    assert dest.resolve().is_relative_to(fixture / 'src')
                    dest.parent.mkdir(exist_ok=True, parents=True)
                    dest.write_bytes(archive.extractfile(item).read())
        assert proc.wait(timeout=60) == 0
    for name, sha in spec['overlay'].items():
        assert digest(hist / name) == sha
        if name.startswith('src/'):
            (fixture / name).write_bytes((hist / name).read_bytes())
    header = fixture / 'src/Test/PrefabCompositionFixture.h'
    code = header.read_text(encoding='utf-8-sig')
    code, count = re.subn(r'^#pragma comment\(linker,"/MAP:.*$', '', code, flags=re.M)
    assert count == 1
    start = code.index('{', code.index('Counts ObserveWorker('))
    header.write_text(code[:start] + observer + code[code.index('inline int Run(', start):], encoding='utf-8')
    for src in spec['sources']:
        assert (fixture / src).is_file(), src
    cm = """cmake_minimum_required(VERSION 3.24)
project(PrefabReplay LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_MSVC_RUNTIME_LIBRARY MultiThreaded)
add_library(common OBJECT
""" + '\n'.join(spec['sources']) + """
)
target_compile_definitions(common PRIVATE CUTUM_PHYSICS_LIGHT_REGISTRY CUBATARIUM_JSON_LEXER_OVERRIDES GLOG_USE_GLOG_EXPORT GLOG_NO_ABBREVIATED_SEVERITIES)
target_compile_options(common PRIVATE /utf-8 /bigobj /Gy /Zc:__cplusplus)
target_include_directories(common PRIVATE
    @base@/generated/json-headers src @base@/_deps/cubatarium_glog-build
    @base@/_deps/cubatarium_glog-src/src @base@/_deps/cubatarium_glog-src/src/windows
    @base@/vcpkg_installed/x64-windows-static/include)
"""
    for name, lib in zip(('original', 'current'), spec['libs'], strict=True):
        assert digest(Path(lib['path'])) == lib['sha256']
        cm += f"""add_executable({name} $<TARGET_OBJECTS:common>)
target_link_libraries({name} PRIVATE "{Path(lib['path']).as_posix()}" @base@/vcpkg_installed/x64-windows-static/lib/glm.lib @base@/vcpkg_installed/x64-windows-static/lib/gflags_static.lib shlwapi dbghelp)
target_link_options({name} PRIVATE /MAP:{work.as_posix()}/{name}.map /INCREMENTAL:NO /OPT:REF)
"""
    (fixture / 'CMakeLists.txt').write_text(cm.replace('@base@', base.as_posix()))


def run(work):
    prepare(work)
    config, build, replay = spec['timeouts_seconds']
    for label, command, timeout in [('configure', spec['commands'][0], config), ('build', spec['commands'][1], build)]:
        with (work / (label + '.log')).open('xb') as log:
            subprocess.run(command, cwd=work, stdout=log, stderr=subprocess.STDOUT, timeout=timeout, check=True)
    for name in ('original', 'current'):
        folder = work / name
        folder.mkdir()
        with (folder / 'trace.log').open('xb') as log:
            result = subprocess.run([work / 'out/Release' / (name + '.exe'), '--prefab-composition', 'report.json'],
                                    cwd=folder, env=dict(os.environ, CUBATARIUM_LOG_DIR=str(folder / 'logs')),
                                    stdout=log, stderr=subprocess.STDOUT, timeout=replay)
        (folder / 'exit.txt').write_text(str(result.returncode))


def verify(work):
    from bisect import bisect_right
    orig = work / 'original'
    current = work / 'current'
    epoch = Path(spec['epoch']['path'])
    assert digest(epoch) == spec['epoch']['sha256']
    old = epoch.read_text(errors='replace')
    trace = (orig / 'trace.log').read_text(errors='replace')
    assert (orig / 'exit.txt').read_text() == '42'
    assert 'prefab epoch entry route=1 prefix=15 live=30344 blocks=3 active=0' in old
    for route, attempts in enumerate((660, 16)):
        key = f'prefab route {route} normal after live=0 blocks=0 attempts={attempts} ok=1'
        assert key in old and key in trace
    assert trace.count('retained ') == 1 and 'retained 1 15 30344 3 1 1 0' in trace
    table = (work / 'original.map').read_text(errors='replace')
    base_address = int(re.search(r'Preferred load address is\s+([0-9a-fA-F]+)', table)[1], 16)
    entries = sorted((int(address, 16) - base_address, symbol) for symbol, address in
                     re.findall(r'^\s+\w{4}:\w{8}\s+(\S+)\s+([0-9A-Fa-f]{16})\s+f\s', table, re.M))
    addresses = [a for a, _ in entries]
    requests = []
    for line in trace.splitlines():
        if not line.startswith('request '):
            continue
        _, size, *frames = line.split()
        stack = []
        for frame in frames:
            address = int(frame, 16)
            idx = bisect_right(addresses, address - 1) - 1
            if 0 <= idx < len(entries) - 1:
                start, name = entries[idx]
                stack.append([frame, name, address - start])
        requests.append(dict(size=int(size), stack=stack))
    assert [row['size'] for row in requests] == [30312, 16, 16]
    for row in requests:
        names = ' '.join(s[1] for s in row['stack'])
        for key in ('Init@LogMessage@google', 'CubatariumLogInfo', 'LoadMerged@UObjectLibrary'):
            assert key in names, (key, names)
        assert any(frame[1] == 'main' for frame in row['stack'])
    assert 'Init@LogMessage@google' in requests[0]['stack'][1][1]
    for row, origin in zip(requests[1:], ('basic_ios', 'basic_streambuf'), strict=True):
        assert origin in row['stack'][1][1] and 'LogStream@LogMessage' in row['stack'][2][1]
    assert (current / 'exit.txt').read_text() == '0'
    report = json.loads((current / 'report.json').read_text())
    assert report['status'] == 'PASS' and report['graph_final_zero'] and report['failed_cases'] == 0
    assert report['old_current_oracles'] and all(phase['pass'] for phase in report['phases'])
    assert [row['route'] for row in report['refusals']] == [0, 1, 2]
    assert all(row['pass'] and row['prefixes'] == row['attempts'] > 0 for row in report['refusals'])
    assert [row['attempts'] for row in report['refusals']] == [660, 15, 9]
    assert report['refusal_and_exact_retry_cases'] == sum(row['prefixes'] for row in report['refusals'])
    paths = ['configure.log', 'build.log', 'original.map', 'current.map', 'current/report.json',
             'fixture/CMakeLists.txt', 'fixture/src/Test/PrefabCompositionFixture.h']
    for name in ('original', 'current'):
        paths.extend([name + '/trace.log', name + '/exit.txt', 'out/Release/' + name + '.exe'])
    if (work / 'link-retry.json').exists():
        paths.extend(['link-retry.json', 'link-chain.json', 'build-retry.log', 'build-final.log'])
    for item in [*spec['libs'], spec['prior']]:
        assert digest(Path(item['path'])) == item['sha256']
    result = dict(status='PASS_A09_MAIN_LOG', result=dict(original_requests=requests,
                  current_routes=report['refusals'], retries=report['refusal_and_exact_retry_cases']),
                  files={path: digest(work / path) for path in paths})
    dest = work / 'verification.json'
    if dest.exists():
        assert json.loads(dest.read_text()) == result
    else:
        with dest.open('x') as out:
            json.dump(result, out, indent=2)
    print(result['status'], result['result']['retries'])


if __name__ == '__main__':
    import sys
    work = Path(spec['artifacts'])
    if len(sys.argv) == 1:
        import tempfile
        work = Path(tempfile.mkdtemp(prefix='main-log-', dir=work.parent))
        print(work, flush=True)
        run(work)
    else:
        assert sys.argv[1:] == ['--verify']
    verify(work)
