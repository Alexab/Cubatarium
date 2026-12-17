"""Finite preregistered Release dependency execution; no desktop launch."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import time

R = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(R / 'tools'))
from engine_build_provenance import source_snapshot
B = R / 'build/desktop-msvc/s4-blockmerge-source/b05-c07-predecessor-release-r1'
H = B.parent


def read(p):
    return json.loads(Path(p).read_text(encoding='utf-8-sig'))


def write(p, v):
    Path(p).write_text(json.dumps(v, indent=2) + '\n', encoding='utf-8')


def ref(p):
    p = Path(p)
    data = p.read_bytes()
    return dict(path=str(p), bytes=len(data), sha256=hashlib.sha256(data).hexdigest())


def process(cmd, path, env):
    path.mkdir(parents=True, exist_ok=False)
    start = time.monotonic()
    with (path / 'stdout.log').open('wb') as out, (path / 'stderr.log').open('wb') as err:
        child = subprocess.Popen(cmd, cwd=R, env=env, stdout=out, stderr=err)
        timeout = False
        try:
            code = child.wait(timeout=1200)
        except subprocess.TimeoutExpired:
            timeout = True
            subprocess.run(['taskkill', '/PID', str(child.pid), '/T', '/F'],
                           stdout=err, stderr=err, timeout=15)
            code = child.wait(timeout=15)
    outcome = dict(command=cmd, exit_code=code, timeout=timeout,
                   seconds=time.monotonic()-start, stdout=ref(path/'stdout.log'),
                   stderr=ref(path/'stderr.log'))
    write(path/'outcome.json', outcome)
    assert code == 0 and not timeout, str(path)
    return ref(path/'outcome.json')


def main():
    B.mkdir(exist_ok=False)
    snapshot = source_snapshot(R)
    old = read(H/'a05-n14-m04-b04-c07-final-r1/routes/full19/raw.json')['cases']
    isolation = read(H/'a05-n14-m04-b04-c07-dependencies-r2/registration.json')['cases']
    assert len(old) == 19 and sum(len(x['request_sizes']) for x in old) == 40
    assert len(isolation) == 8
    registration = dict(source=snapshot, contract=ref(R/'docs/streaming/S4_02_B05_C07_PREDECESSOR_RELEASE_CONTRACT_2026_12_11.json'),
                        driver=ref(__file__), old19=ref(H/'a05-n14-m04-b04-c07-final-r1/routes/full19/raw.json'),
                        isolation_registration=ref(H/'a05-n14-m04-b04-c07-dependencies-r2/registration.json'))
    write(B/'registration.json', registration)
    env = os.environ.copy()
    env['CUBATARIUM_FORCE_CPU'] = '1'
    for k in ('CUBATARIUM_G03_ALLOCATION_DIAGNOSTIC', 'CUBATARIUM_RELIGHT_AUDIT',
              'CUBA_WORLD_COLUMN_SOURCE_TRACE', 'CUBA_WORLD_COLUMN_SAVE_TRACE',
              'CUBA_TRACE_CHUNK', 'CUBA_TRACE_DIRTY_OWNER'):
        env.pop(k, None)
    targets = ['world_owned_storage_test', 'root_storage_source_test', 'column_flow_scheduler_test']
    build = process(['cmake', '--build', 'build/desktop-msvc', '--config', 'Release',
                     '--target', *targets, '--parallel', '8'], B/'build', env)
    assert source_snapshot(R) == snapshot
    exes = {}
    for name in targets:
        p = B/(name+'.exe')
        shutil.copy2(R/'build/desktop-msvc/Release'/(name+'.exe'), p)
        exes[name] = ref(p)
    rows = []

    def run(label, args, check, target='world_owned_storage_test'):
        assert source_snapshot(R) == snapshot
        dest = B/label
        raw = dest/'raw.json'
        argv = [str(x).replace('<raw>', str(raw)) for x in args]
        outcome = process([exes[target]['path'], *argv], dest, env)
        data = read(raw) if raw.exists() else None
        check(data, dest)
        assert source_snapshot(R) == snapshot
        rows.append(dict(id=label, status='PASS', outcome=outcome,
                         raw=ref(raw) if raw.exists() else None))
        write(B/'checkpoint.json', dict(completed=len(rows), last=label))
        print('PASS '+label, flush=True)
        return data

    def need(condition):
        assert condition

    current = run('full19', ['--column-flow-record-writers', '<raw>'],
                  lambda x,p: need(x['status']=='PASS_ACTUAL_B04_POSITIVES_REQUIRES_ORIGINAL_CUTOFFS_AND_FULL_B04' and len(x['cases'])==19))
    for i, (new, prior) in enumerate(zip(current['cases'], old)):
        assert new['request_sizes'] == prior['request_sizes']
        assert new['selected_case']==i and new['selected_prefix']==-1
        assert all(new[k] for k in ('passed','semantic_source_before_node','common_source_before_node','same_input_retry_complete','data_preserved'))
    common = run('common', ['--column-record-birth-source', '<raw>'],
                 lambda x,p: need(x['status'].startswith('PASS') and [c['id'] for c in x['cases']]==['D1','D2','D3','D4','D5'] and all(c['passed'] for c in x['cases'])))
    layout = common['layout_before_gate']
    assert [layout[k] for k in ('node','sentinel','fixed_source','world_expected','world_coallocated_expected')]==[304,304,344,19744,19760]
    run('provenance', ['--column-record-writer-provenance','<raw>'],
        lambda x,p: need(x['status'].startswith('PASS') and x['boundary_checks']==[True]*3 and [c['id'] for c in x['cases']]==['P1','P2','P3']))
    for name, target in [('world','world_owned_storage_test'), ('root','root_storage_source_test')]:
        run(name, ['<raw>'], lambda x,p: need(x['status'].startswith('PASS')), target)
    run('scheduler', [], lambda x,p: need((p/'stdout.log').read_text(encoding='utf-8').endswith('column_flow_scheduler_test: OK\n')), 'column_flow_scheduler_test')
    for i, prior in enumerate(old):
        for prefix in range(len(prior['request_sizes'])):
            def gate(x,p):
                assert x['selected_case']==i and x['selected_prefix']==prefix and x['passed']
                assert x['same_input_retry_complete'] and x['data_preserved']
                assert x['refusal']['accepted_owner_and_data_preserved']
            run(f'flow40/{i:02d}-{prefix:02d}', ['--column-flow-record-writers-case',i,prefix,'<raw>'], gate)
    for row in isolation:
        prior_path = Path(row['qualified_positive']['path'])
        assert ref(prior_path)==row['qualified_positive']
        prior = read(prior_path)
        run('isolation8/'+row['id'], ['--relit-world-isolation',prior['case'],row['profile'],'<raw>'],
            lambda x,p: need(x==prior and x['query_requests']==0 and x['owner_ticket_and_source_preserved']))
    assert len(rows)==54 and source_snapshot(R)==snapshot
    write(B/'summary.json',dict(status='PASS_CURRENT_PREDECESSOR_RELEASE6_FLOW40_ISOLATION8_DEPENDENCIES_OPEN',
        build=build, executables=exes, registration=ref(B/'registration.json'), rows=rows,
        B05_complete=False,C07_complete=False,C08_complete=False,full_S0_S6_complete=False))
    print('PASS_CURRENT_PREDECESSOR_RELEASE54_DEPENDENCY_LEAF',flush=True)


if __name__ == '__main__':
    main()
