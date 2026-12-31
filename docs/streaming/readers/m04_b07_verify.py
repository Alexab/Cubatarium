"""Independent original14/current native2 and exact B06 dependency disposition."""
import copy
import hashlib
import json
from pathlib import Path
import runpy
import subprocess
import sys

R=Path(__file__).resolve().parents[3];D=R/'docs/streaming'
H=R/'build/desktop-msvc/s4-blockmerge-source';B=H/'m04-b07-final14-r1';N=H/'m04-b07-native2-r1'
sys.path.insert(0,str(R/'tools'))
from engine_build_provenance import source_snapshot,validate_record
from engine_smoke_run import world_fingerprint
REFS={}


def ref(p):
    p=Path(p);b=p.read_bytes();v=dict(path=str(p),sha256=hashlib.sha256(b).hexdigest(),bytes=len(b));REFS[v['path']]=v;return v
def read(p):ref(p);return json.loads(Path(p).read_text(encoding='utf-8-sig'))
def verify(v):assert ref(v['path'])==v,v['path'];return Path(v['path'])
def linked(v):return read(verify(v))
def old(path):return subprocess.check_output(['git','show','54d7e8f5c2e57078d2cfc1d2cf7c7e585c974bd8:'+path],cwd=R).decode('utf-8').replace('\r\n','\n')


def units(value,current):
    assert value['status']=='PASS_ORIGINAL14_RELEASE_ROUTES_NATIVE_SOURCE_JOIN_OPEN'
    reg=linked(value['registration']);assert reg['source']==current
    parent=linked(reg['parent']);verify(reg['driver']);verify(reg['contract'])
    assert reg['routes']==parent['commands']['routes'] and len(reg['routes'])==14
    build=linked(value['build']);assert build['exit_code']==0 and not build['timeout'] and build['seconds']<=1200
    assert build['command']==parent['commands']['build'].split()
    for k in ('stdout','stderr'):verify(build[k])
    assert len(value['executables'])==8
    for exe in value['executables'].values():verify(exe)
    assert len(value['rows'])==14
    markers={7:'column_flow_scheduler_test: OK',8:'column_emerge_bump_test: OK',9:'column_desired_stage_test: OK',10:'column_job_graph_stage_test: PASS',11:'chunk_render_demand_test OK',12:'pending_light_coverage_test: OK',13:'demanded_air_lifetime_test: OK',14:'light_calculation_certificate_test: OK'}
    for i,row in enumerate(value['rows'],1):
        assert row['index']==i and row['status']=='PASS' and row['original_route']==reg['routes'][i-1]
        out=linked(row['outcome']);assert out['exit_code']==0 and not out['timeout'] and out['seconds']<=1200
        for key in ('stdout','stderr'):verify(out[key])
        tokens=row['original_route'].split();assert row['executable']==value['executables'][tokens[0][:-4]]
        expected=[row['executable']['path'],*[row['raw']['path'] if x.startswith('<') else x for x in tokens[1:]]]
        assert out['command']==expected
        if i<=6:
            raw=linked(row['raw']);assert raw['status'].startswith('PASS') and 'exception' not in raw
        else:assert Path(out['stdout']['path']).read_text(encoding='utf-8').rstrip().endswith(markers[i])


def main():
    current=source_snapshot(R)
    u=read(B/'summary.json');units(u,current)
    b06=read(D/'S4_02_M04_B06_COMMITTED_ACCEPTANCE_2026_12_11.json')
    assert b06['B06_complete'] and b06['source_sha256']==current['sha256']
    for key in ('verification','committed_witness','preacceptance'):verify(b06[key])
    prior=linked(b06['verification'])
    for item in prior['refs']:verify(item)
    b05=read(D/'S4_02_A05_N14_M04_II_B05_COMMITTED_ACCEPTANCE_2026_12_11.json');assert b05['B05_complete']
    for key in ('verification','committed_witness','preacceptance'):verify(b05[key])
    # Exact complete compile-input delta: no renderer/queue/producer/fixture change
    # is hidden by a handpicked list of files used for REUSE below.
    changed=subprocess.check_output(['git','diff','--name-only','54d7e8f5c2e57078d2cfc1d2cf7c7e585c974bd8','HEAD','--','src','tools','shaders','cmake','CMakeLists.txt'],cwd=R,text=True).splitlines()
    expected=['src/Test/ColumnRecordSourceLifecycleFixture.h','src/Test/CooperativeTerrainLifecycleSourceFixture.h','src/Test/WorldOwnedStorageTest.cpp','src/World/Streaming/ColumnRecord.h','src/World/Streaming/ColumnRecordBirthSource.h','src/World/Streaming/ColumnRecordNodeLayout.h']
    assert changed==expected
    for p in changed:ref(R/p)
    store=(R/'src/World/Streaming/ColumnRecord.h').read_text(encoding='utf-8')
    assert store.replace('    out.node_request_bytes=ColumnRecordNodeRequestBytes<decltype(Records)>();\n','').replace('void InvalidateFlowIntents() { ++FlowIntentGeneration; Birth.Advance(Birth.revision); }','void InvalidateFlowIntents() { ++FlowIntentGeneration; }')==old('src/World/Streaming/ColumnRecord.h')
    birth=(R/'src/World/Streaming/ColumnRecordBirthSource.h').read_text(encoding='utf-8')
    inverse=birth.replace('#include "World/Streaming/ColumnRecordNodeLayout.h"\n','').replace('  size_t node_request_bytes{}; // Actual admitted native map representation; snapshot only.\n','').replace('    if(!ColumnRecordNativeNodeProfileSupported()||node_request_bytes!=304||\n       !n||*n>=SIZE_MAX/node_request_bytes)return std::nullopt;\n    return (static_cast<size_t>(*n)+1)*node_request_bytes;','    if(!n||*n>=SIZE_MAX/304)return std::nullopt;\n    return (static_cast<size_t>(*n)+1)*304;').replace('&&node_request_bytes==s.node_request_bytes','')
    assert inverse==old('src/World/Streaming/ColumnRecordBirthSource.h')
    dependencies=['src/World/Core/World.cpp','src/World/Core/MarkRelitInstall.cpp','src/World/Streaming/ColumnFlowExecutor.cpp','src/World/Streaming/ChunkEmergeCoordinator.cpp','src/App/Platform/ColumnRecordWritersProbe.h']
    dependencies+=subprocess.check_output(['git','ls-files','src/Test/Native/*.h'],cwd=R,text=True).splitlines()
    unchanged=[]
    for p in dependencies:
        assert (R/p).read_text(encoding='utf-8')==old(p),p
        unchanged.append(ref(R/p))
    for p,operand in [('src/World/Core/World.cpp','data.source_revision=ColumnRecords.Birth.revision'),('src/World/Streaming/ColumnFlowExecutor.cpp','data.source_revision=birth.revision'),('src/World/Streaming/ChunkEmergeCoordinator.cpp','data.source_revision=birth.revision')]:assert operand in (R/p).read_text(encoding='utf-8')
    # Changed lifecycle predicates are tested by B06 at the identical snapshot.
    focus=read(H/'m04-b06-focused-r1/summary.json')
    lifecycle=linked(linked(next(x for x in focus['rows'] if x['case']=='lifecycle')['outcome'])['raw'])
    runpy.run_path(str(Path(__file__).with_name('m04_b06_verify.py')))['lifecycle'](lifecycle)
    n=read(N/'summary.json');assert n['status']=='PASS_CURRENT_B07_FULL_FLAT_NATIVE2' and len(n['rows'])==2
    reg=linked(n['registration']);assert reg['source']==current
    for key in ('driver','reader','original_driver','contract','executable','provenance','membership'):verify(reg[key])
    record=linked(reg['provenance']);validate_record(record,current,reg['executable']['path']);validate_record(record,current,R/'bin/Cubatarium.exe')
    v=runpy.run_path(str(Path(__file__).with_name('b05_native57_verify.py')));v['evaluate'].__globals__['B']=N
    specs={x['id']:x for x in reg['selected_cases']}
    assert set(specs)=={'U34-g05-open-sky-consume-full','U35-g05-open-sky-consume-flat'}
    for row in n['rows']:v['evaluate'](row,specs[row['id']],record)
    newgl={row['profile']:linked(row['artifacts'][1])['gl'] for row in n['rows']}
    # Each old physical outcome retains its real old executable/source/profile;
    # only logical branch qualification is reused, not 72 current executions.
    mapping=[]
    for directory,summary_name,count in [('b05-c07-current-native57-r1','physical25-summary.json',25),('b05-c07-current-native57-r2','gpu32-summary.json',32),('b05-current-native15-r2','summary.json',15)]:
        priorbase=H/directory;s=read(priorbase/summary_name);assert len(s['rows'])==count
        if count==15:
            evaluator=runpy.run_path(str(Path(__file__).with_name('b05_native15_verify.py')));prior_record=linked(s['provenance']);verify(s['executable'])
            validate_record(prior_record,prior_record['source'],s['executable']['path'])
        else:
            registration=read(priorbase/'registration.json');prior_record=linked(registration['provenance']);verify(registration['executable'])
            validate_record(prior_record,registration['source'],registration['executable']['path'])
            evaluator=runpy.run_path(str(Path(__file__).with_name('b05_native57_verify.py')));evaluator['evaluate'].__globals__['B']=priorbase
            oldspecs={x['id']:x for x in linked(registration['membership'])['rows']}
        for row in s['rows']:
            if count==15:evaluator['assess'](row,prior_record);label=row['case']
            else:evaluator['evaluate'](row,oldspecs[row['id']],prior_record);label=row['id']
            for key in ('process','restoration'):verify(row[key])
            for artifact in row['artifacts']:verify(artifact)
            gl=linked(row['artifacts'][1])['gl'];fresh=newgl[row['profile']]
            assert gl['renderer']==fresh['renderer'] and gl['version'].split(' Context ')[-1]==fresh['version'].split(' Context ')[-1]
            mapping.append(dict(id=label,profile=row['profile'],disposition='REVALIDATE_AFFECTED_EXECUTED_CURRENT' if label in specs else 'REUSE_UNCHANGED_LOGICAL_BRANCH',prior_summary=ref(priorbase/summary_name),prior_process=row['process'],prior_artifacts=row['artifacts'],prior_executable_sha256=prior_record['exe_sha256'],proof='B06_EXACT_INVERSE_UNCHANGED_RENDER_PRODUCER_QUEUE_AND_FIXTURE_PLUS_CURRENT_LIFECYCLE_AND_NATIVE2'))
    assert len(mapping)==len({x['id'] for x in mapping})==72
    assert ref(R/'bin/config.json')['sha256']==v['CONFIG'] and world_fingerprint(R/'bin/worlds/EngineSmoke_N12Qualification_20261204_r1')==v['WORLD']
    assert not (R/'bin/.engine-smoke.lock').exists() and source_snapshot(R)==current
    negatives=[]
    for name in ('missing-route','route-status','timeout','wrong-route'):
        bad=copy.deepcopy(u)
        if name=='missing-route':bad['rows'].pop()
        elif name=='route-status':bad['rows'][0]['status']='INCOMPLETE'
        elif name=='timeout':bad['build']['sha256']='0'*64
        else:bad['rows'][0]['original_route']='different.exe'
        try:units(bad,current)
        except (AssertionError,KeyError,ValueError):negatives.append(name)
        else:raise AssertionError('unrejected unit reader mutation '+name)
    output=dict(status='PASS_ORIGINAL_B07_RELEASE14_CURRENT_NATIVE2_DEPENDENCIES_PRECOMMIT',reader=ref(__file__),contract=ref(D/'S4_02_M04_B07_FINAL14_CONTRACT_2026_12_11.json'),source_sha256=current['sha256'],unit_summary=ref(B/'summary.json'),native_summary=ref(N/'summary.json'),source_delta=changed,unchanged_native_dependencies=unchanged,dependency_mapping=mapping,reused_logical_cases=70,revalidated_current_native_cases=2,current_native_launches=2,scope_proof='Snapshot operand is304 for every real supported map; Same compares two304 values. Exact inverse excludes record/map/queue/render/producer mutations. Flow invalidation now advances observational source revision only; actual fresh producer factories read that revision before admission, and B06 tests currentness/overflow/zero-allocation/pricing on this identical source. Historical native sources/executables remain historical; selected physical2 exercise final canonical Full/Flat.',negative_reader_controls=negatives,refs=list(REFS.values()),B07_complete=False,M04_complete=False,N14_complete=False,full_S0_S6_complete=False)
    path=B/'independent-verification.json';assert not path.exists();path.write_text(json.dumps(output,indent=2)+'\n',encoding='utf-8');print(output['status'])


if __name__=='__main__':main()
