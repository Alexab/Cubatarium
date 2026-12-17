"""Named logger roots and active macros for the desktop Release build."""
import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys
import xml.etree.ElementTree as ET

root = Path(__file__).resolve().parents[3]
base = root / 'build/desktop-msvc'
spec = json.loads((Path(__file__).parents[1] / 'S4_02_A09_SITES_2026_12_13.json').read_text())
work = Path(spec['artifacts'])
widths = {
    'utilities': dict(g_program_invocation_short_name=8, g_main_thread_pid=4, g_my_user_name=32, g_reason=8),
    'signalhandler': dict(kFailureSignals=80, kFailureSignalHandlerInstalled=1, g_failure_writer=8, signaled=8),
    'raw_logging': dict(crashed=8, crash_reason=288, crash_buf=3001),
    'vlog_is_on': dict(vmodule_mutex=80, vmodule_list=8, cached_site_list=8, inited_vmodule=1),
}


def digest(file):
    return hashlib.sha256(file.read_bytes()).hexdigest()


def checked(row):
    path = Path(row['path'])
    assert digest(path) == row['sha256'], path
    return path


def compile_profile(folder):
    cache = (base / 'CMakeCache.txt').read_text(encoding='utf-8-sig')
    vs = Path(re.search(r'CMAKE_GENERATOR_INSTANCE:INTERNAL=(.*)', cache)[1])
    dev = vs / 'Common7/Tools/VsDevCmd.bat'
    script = ['@echo off', f'call "{dev}" -arch=x64 -host_arch=x64', 'if errorlevel 1 exit /b 1']
    for project, unit in spec['jobs']:
        tree = ET.parse(checked(project))
        file = checked(unit)
        name = file.stem
        assert file in [Path(n.get('Include')) for n in tree.findall('.//{*}ClCompile[@Include]')]
        opts = tree.find('.//{*}ItemDefinitionGroup/{*}ClCompile')
        def value(key):
            return opts.findtext('{*}' + key, '').replace('%(' + key + ')', '')
        assert value('RuntimeLibrary') == 'MultiThreaded' and value('LanguageStandard') == 'stdcpp17'
        args = ['/nologo /std:c++17 /MT /O2 /EHsc /utf-8 /external:W0', value('AdditionalOptions')]
        for tag, prefix in [('AdditionalIncludeDirectories', '/I'), ('PreprocessorDefinitions', '/D')]:
            args.extend(prefix + '"' + item.replace('"', '\\"') + '"' for item in value(tag).split(';') if item)
        assert '/D"NDEBUG"' in args
        (folder / (name + '.rsp')).write_text('\n'.join(args))
        script.extend([f'cl @{name}.rsp /P /Fi{name}.i "{file}"', 'if errorlevel 1 exit /b 1'])
        if name in widths:
            code = f'#include "{file.as_posix()}"\nnamespace google {{\n'
            for symbol, size in widths[name].items():
                code += f'static_assert(sizeof({symbol}) == {size}, "{symbol}");\n'
            (folder / (name + '.cpp')).write_text(code + '}\n')
            script.extend([f'cl @{name}.rsp /Zs {name}.cpp', 'if errorlevel 1 exit /b 1'])
    (folder / 'profile.cmd').write_text('\n'.join(script + ['echo WIDTHS_OK']))
    with (folder / 'compiler.log').open('xb') as log:
        subprocess.run(['cmd.exe', '/d', '/c', 'profile.cmd'], cwd=folder, stdout=log,
                       stderr=subprocess.STDOUT, timeout=spec['timeout_seconds'], check=True)


def inventory():
    sites = {}
    forbidden = re.compile(r'\b(?:EnableLogCleaner|SetVLOGLevel|InitVLOG\w*|InstallPrefixFormatter|SetLogDestination|AddLogSink|SetLogger|FLAGS_v|FLAGS_vmodule)\b')
    for rel in subprocess.check_output(['git', 'ls-files', 'src'], cwd=root, text=True).splitlines():
        p = Path(rel)
        if p.parts[1] in ('Test', 'ThirdParty') or p.suffix.lower() not in ('.h', '.hpp', '.cpp', '.cc', '.cxx', '.inl'):
            continue
        source = (root / p).read_text(encoding='utf-8-sig', errors='replace')
        assert not forbidden.search(source), rel
        for match in re.finditer(r'\b([A-Z_]*LOG[A-Z_]*)\s*\(', source):
            sites.setdefault(match[1], []).append([rel, 1 + source.count('\n', 0, match.start())])
    return sites


def active(vlog, mdi, logging):
    return ('FLAGS_v >= (1)' in vlog and 'vlocal__' not in vlog
            and 'ColumnRecord decide shadow mismatch' in vlog
            and 'UMdiVertexPoolStore::SubmitIndirectCommands(' in mdi
            and 'DrawIndirect unavailable' not in mdi
            and 'bool enabled_{false}' in logging and 'if (log_cleaner.enabled())' in logging
            and 'sizeof(log_cleaner)' in logging and logging.count('log_cleaner.Enable(') == 2)


def join(msg, inline, config):
    if not all(row and row.get('status') == 'PASS' for row in (msg, inline, config)):
        return None
    n = inline['source_os_threads']
    if (msg['source_domain']['os_threads'] != n or msg['named_static_inline'] != inline['base_named_static']
            or msg['named_tls_inline'] != inline['base_named_tls'] or inline['widths'][0] != 82
            or msg['layout'] != [30312, 8, 30312, 1, 60624, 30001, 232, 779]
            or msg['named_static_inline'] != 60624 + 779 or n != 8 or msg['named_tls_inline'] != n * 30377
            or not inline['whole_parent_once'] or not inline['e11_readers_once']):
        return None
    fixed = config['full'][6]
    if fixed != 496 or any(config[k][6] != fixed for k in ('removed', 'after_shutdown')):
        return None
    previous = inline['base_named_static'] + inline['base_named_tls'] + inline['additional_static'] + inline['additional_tls']
    if previous != inline['joined_named_inline']:
        return None
    extras = {key: sum(row.values()) for key, row in widths.items()}
    new = fixed + sum(extras.values())
    return dict(sample_threads=n, message_tls_per_thread=30313, noise_tls_per_thread=64,
                adapter_already_in_W03=82, W02_message_static=61403,
                W04_config_static_including_cleaner_and_flags=fixed, optional_units_reserved_once=extras,
                named_log_static_upper=61403 + 82 + new, W03_sample=previous,
                joined_sample_named_inline_upper=previous + new,
                selected_config_requests_after_shutdown=config['after_shutdown'][7])


def verify(folder):
    assert (folder / 'compiler.log').read_text(errors='replace').strip().endswith('WIDTHS_OK')
    sources = {}
    for project, unit in spec['jobs']:
        checked(project)
        name = checked(unit).stem
        sources[name] = (folder / (name + '.i')).read_text(errors='replace')
        if name in widths:
            code = (folder / (name + '.cpp')).read_text()
            for symbol, size in widths[name].items():
                assert f'static_assert(sizeof({symbol}) == {size},' in code
    sites = inventory()
    assert {k: len(v) for k, v in sites.items()} == {'LOG': 69, 'VLOG': 1, 'LOG_FIRST_N': 1}, list(sites)
    adapter = checked(spec['adapter']).read_text()
    assert 'google::InstallFailureSignalHandler();' in adapter and 'GetLogAdapterRuntimeInlineBytes()' in adapter
    v, = [line for line in sources['ColumnRecordCoordinator'].splitlines() if 'ColumnRecord decide shadow mismatch' in line]
    mdi, log = sources['MdiVertexPoolStore'], sources['logging']
    assert active(v, mdi, log)
    assert not active(v.replace('FLAGS_v', 'other'), mdi, log)
    assert not active(v, mdi + 'DrawIndirect unavailable', log)
    assert not active(v, mdi, log.replace('bool enabled_{false}', 'bool enabled_{true}'))
    assert 'SymInitializer' not in sources['symbolize'] and 'SymbolizeAndDemangle' not in sources['symbolize']
    for token in ('g_program_invocation_short_name = const_basename(argv0)', 'g_program_invocation_short_name = nullptr',
                  'static string g_my_user_name;', 'g_my_user_name = user;', 'g_my_user_name = "invalid-user"'):
        assert token in sources['utilities']
    msg, inline, config, provenance, prior = [json.loads(checked(f).read_text(encoding='utf-8-sig')) for f in spec['inputs']]
    assert provenance['config'] == 'Release' and provenance['exe_sha256'] == digest(root / 'bin/Cubatarium.exe')
    assert prior['result']['source'] == spec['source']
    assert json.loads(checked(spec['prior']).read_text())['head'] == spec['head']
    sys.path.insert(0, str(root / 'tools'))
    from engine_build_provenance import source_snapshot
    assert source_snapshot(root)['sha256'] == spec['source']
    profile = join(msg, inline, config)
    assert profile and not join(msg, inline, None)
    assert not join(msg, dict(inline, source_os_threads=7), config)
    assert not join(msg, dict(inline, joined_named_inline=inline['joined_named_inline'] + 82), config)
    result = dict(status='PASS_A09_SITES', result=dict(profile=profile, widths=widths, source_sites=sites,
        controls_rejected=['different VLOG', 'MDI fallback', 'enabled cleaner', 'missing config', 'thread mismatch', 'duplicate adapter'],
        paths=['MSVC VLOG tests FLAGS_v directly. No per-site VModule allocation. MDI LOG_FIRST_N excluded here.',
               'LogCleaner object already in W04. Default disabled, no project activation. No active scan in this profile.',
               'Program basename borrows argv or literal until shutdown. Username object lives for process. External capacity backing separate.',
               'Signal table and writer counted once. No glog SymInitializer in this target. Application symbol resolution and CRT external.',
               'Optional translation units charged once even if omitted by linker. No loaded image size inference.']),
        evidence={p.name: digest(p) for p in sorted(folder.iterdir()) if p.suffix in ('.i', '.rsp', '.cpp', '.log', '.cmd')})
    dest = work / 'verification.json'
    if dest.exists():
        assert json.loads(dest.read_text()) == result
    else:
        with dest.open('x') as out:
            json.dump(result, out, indent=2)
    print(result['status'], profile)


if __name__ == '__main__':
    folder = work / 'verified'
    if len(sys.argv) == 1:
        folder.mkdir()
        compile_profile(folder)
    else:
        assert sys.argv[1:] == ['--verify']
    verify(folder)
