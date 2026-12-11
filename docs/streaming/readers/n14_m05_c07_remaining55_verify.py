"""Original native72 dispositions via exact current shared functions,not fake native reports."""
import copy,hashlib,json,runpy,sys
from pathlib import Path
R=Path(__file__).resolve().parents[3];H=R/'build/desktop-msvc/s4-blockmerge-source';D=R/'docs/streaming';B=H/'n14-m05-c07-remaining55-r1';REFS={}
sys.path.insert(0,str(R/'tools'))
from engine_build_provenance import source_snapshot,validate_record
from engine_smoke_run import world_fingerprint
def ref(p):
    p=Path(p);b=p.read_bytes();v=dict(path=str(p.resolve()),sha256=hashlib.sha256(b).hexdigest(),bytes=len(b));REFS[v['path']]=v;return v
def read(p):ref(p);return json.loads(Path(p).read_text(encoding='utf-8-sig'))
def verify(v):assert ref(v['path'])==v,v['path'];return Path(v['path'])
def linked(v):return read(verify(v))
def process(v,limit=1200):
    assert v['exit_code']==0 and not v['timeout'] and 0<v['seconds']<=limit
    verify(v['stdout']);verify(v['stderr'])
def physical(raw,spec):
    assert raw['profile']==spec['profile'] and raw['prefix']==-1 and raw['status'].startswith('PASS') and 'exception' not in raw
    assert raw['ordinary_refusals']==0 and raw['bad_alloc_propagated'] is False
    assert len(raw['request_sizes'])==raw['attempts'] and all(x>0 for x in raw['request_sizes'])
    full=spec['profile']=='full';family=spec['family'];a=raw['after_operation'];retry=raw['same_input_retry'];c=raw['consumer']
    for v in (a,retry):assert v['complete'] and v['data_preserved'] and v['predecessor_preserved']
    assert c['complete']
    if 'source_before_node' in raw:assert raw['source_before_node']
    if family in ('g02','legacy-enclosure'):
        assert c['current_physical_publication'] and c['publication']>a['publication'] and c['published_light']==c['current_light']>0
        if family=='g02':assert c['retry_marker_retired']
    else:
        equivalent=raw['equivalent_key'];assert equivalent['complete'] and equivalent['data_preserved'] and equivalent['predecessor_preserved'] and raw['equivalent_birth_unchanged']
        assert raw['passive_requests']==0 and raw['passive_source_and_strong_owners_unchanged'] and raw['passive_retained_accounting_unchanged']
        assert c['data_preserved']
        if family!='g05':assert c['current_publication'] and c['published_light']==c['current_light']>0
    if family=='g03':
        s=raw['physical_setup'];assert s['lifecycle_complete'] and s['lifecycle_executed'] is ('lifecycle' in spec['selector'])
        if s['lifecycle_executed']:assert s['incarnation_changed'] and s['empty_owner_mask']==0 and s['retired_records']==int(full)
    if family=='g04':assert a['accepted_owner_preserved'] and a['entered_execute'] is (spec['selector']!='planner-partial') and a['progress_honest'] and c['terminal_pending_cleared']
    if family=='trusted':
        assert raw['physical_setup']['actual_saved_then_loaded'] and raw['physical_setup']['incarnation_changed']
        assert a['accepted_owner_preserved'] and a['actual_path_observed'] and a['entered_execute'] and a['birth_unchanged']
        assert c['all_current_publications'] and not c['sticky'] and c['publication']>a['publication'] and c['current_column_light'] and c['disk_light_complete']
        assert c['epoch']==a['epoch']>0 and c['incarnation']==a['incarnation']>0
        assert 0<raw['elapsed_ms']<10000
    if family=='g05':
        assert raw['foreign_requests']==0 and 0<raw['elapsed_ms']<10000
        kind,path=spec['selector'].removeprefix('gpu-').rsplit('-',1);assert raw['case']==kind and raw['path']==path
        before=raw['before'];states=(a,retry,raw['equivalent_key']);identity=(before['demand']['epoch'],before['demand']['incarnation']);assert min(identity)>0
        for state in (*states,c):assert (state['demand']['epoch'],state['demand']['incarnation'])==identity
        for state in states:
            assert all(state[k] for k in ('data_and_field_preserved','accepted_owner_preserved','source_current','entered_execute','actual_path_observed'))
            assert state['consume_path_entries']==int(path=='consume')
        assert c['current'] and c['drawable'] and all(not c[k] for k in ('dirty','inflight','pending_gpu','cpu_owner'))
        assert c['completed']==0
        if full:
            assert c['gpu_resident'] and c['gpu_live_draw'] and c['gpu_token']>0 and c['publication']>before['publication']
            assert c['source_geom']==c['published_geom'] and c['meshed_light']==c['published_light']==raw['physical_setup']['physical']['field']
            if not kind.startswith('open-sky'):
                assert a['stall']==(0 if kind=='queued' else 1 if kind=='stall-first' else 8)
                assert a['prefer_kick_calls']==before['prefer_kick_calls']+int(kind=='stall-kick') and a['queued'] and a['inflight']
            else:assert c['demand']['open_sky_published'] and not c['demand']['open_sky_pending']
        else:assert c['gpu_token']==0 and c['publication']==before['publication'] and all(s['progress']==s['stall']==0 and not s['pending_gpu'] for s in (*states,c))
        if kind=='open-sky-sla':assert raw['physical_setup']['real_wait_ms']>=3100
def complete_table(rows):
    assert len(rows)==len({r['id'] for r in rows})==72
    assert not any(r['current_disposition'].startswith('PENDING') for r in rows)
    assert sum(r['current_disposition'] in ('PASS_CURRENT_EXECUTION','PASS_CURRENT_DESKTOP_GL43_EXECUTION') for r in rows)==3
def main():
    assert not (B/'verification.json').exists()
    summary=read(B/'summary.json');assert summary['status']=='PASS_CURRENT_SHARED_POSITIVES55_REQUIRES_NATIVE_SOURCE_JOIN'
    reg=linked(summary['registration']);linked(reg['contract']);verify(reg['driver']);verify(reg['executable']);current=source_snapshot(R);assert reg['source']==current
    correction=read(B/'reader-correction.json');assert correction['reader_sha256']==ref(B/'reader-original-partial-gate.py')['sha256']
    table=linked(reg['membership']);pending={x['id']:x for x in table['rows'] if x['current_disposition'].startswith('PENDING')};assert len(pending)==55
    assert len(summary['rows'])==len(reg['cases'])==55 and {r['id'] for r in summary['rows']}==set(pending)
    driver=runpy.run_path(str(Path(__file__).with_name('n14_m05_c07_remaining55_run.py')));args=driver['arguments']
    coord=read(H/'n14-m05-c07-coordinator15-r1/verification.json');assert coord['source_sha256']==current['sha256'] and len(coord['coordinator_rows'])==15
    for x in coord['refs']:verify(x)
    for rp in ('S4_02_M05_C06_COMMITTED_ACCEPTANCE_2026_12_12.json','S4_02_M05_C07_FROZEN_PROGRESS_2026_12_12.json','S4_02_M05_C07_COORDINATOR15_PROGRESS_2026_12_12.json'):
        receipt=read(D/rp);w=read(receipt['required_committed_witness']);assert w['receipt']==ref(D/rp) and w['source_sha256']==current['sha256'];linked(receipt['verification'])
    frozen=read(H/'n14-m05-c07-frozen-r1/registration.json');assert frozen['source']==current and frozen['unit_executable']['sha256']==reg['executable']['sha256']
    record=linked(frozen['provenance']);validate_record(record,current,verify(frozen['executable']));validate_record(record,current,R/'bin/Cubatarium.exe')
    native_reader=runpy.run_path(str(Path(__file__).with_name('b05_native57_verify.py')));ref(Path(__file__).with_name('b05_native57_verify.py'))
    old={};oldregs=[]
    for directory,name in [('b05-c07-current-native57-r1','physical25-summary.json'),('b05-c07-current-native57-r2','gpu32-summary.json')]:
        directory=H/directory;s=read(directory/name);r=linked(s['registration']);oldregs.append(r);oldrecord=linked(r['provenance']);validate_record(oldrecord,r['source'],verify(r['executable']))
        specs={v['id']:v for v in linked(r['membership'])['rows']};native_reader['evaluate'].__globals__['B']=directory
        for row in s['rows']:
            if row['id'] not in pending:continue
            native_reader['evaluate'](row,specs[row['id']],oldrecord);old[row['id']]=row
            for value in row['artifacts']:linked(value)
            p=linked(row['process']);verify(p['stdout']);verify(p['stderr']);linked(row['restoration'])
    assert set(old)==set(pending)
    # Pin all shared algorithms and native wrappers to their actual historical
    # compilation inputs. M05 production changes are tested by fresh shared55,
    # not mislabeled as unchanged and not reduced to safe-coordinate sampling.
    nativefiles=['src/Test/Native/ColumnRecordWriterCases.h','src/Test/Native/FocusRepairLifecycleCases.h','src/Test/Native/RelitPlannerCases.h','src/Test/Native/RelitGpuRepairCases.h','src/Test/Native/RelitGpuQueueReadiness.h','src/Test/Native/RelitTrustedStickyCases.h','src/App/Platform/ColumnRecordWritersProbe.h','src/App/Platform/WindowManager.cpp']
    for p in nativefiles:
        ref(R/p);assert all(r['source']['files'][p]==current['files'][p] for r in oldregs),p
    native=(R/'src/App/Platform/ColumnRecordWritersProbe.h').read_text(encoding='utf-8')
    bridges={
      'g03':('FocusRepairLifecycleCases','src/Test/FocusRepairLifecycleFixture.h',('Configure','Operation','Inspect','Consume')),
      'g04':('RelitPlannerCases','src/Test/RelitPlannerFixture.h',('Configure','Operation','Inspect','Consume')),
      'g05':('RelitGpuRepairCases','src/Test/RelitGpuRepairFixture.h',('Configure','Operation','Inspect','Consume')),
      'trusted':('RelitTrustedStickyCases','src/Test/RelitTrustedStickyFixture.h',('Configure','Operation','Inspect','Consume'))}
    for family,(shared,path,calls) in bridges.items():
        unit=(R/path).read_text(encoding='utf-8');ref(R/path);assert 'using Shared='+shared in unit.replace(' ','') or 'usingShared='+shared in unit.replace(' ','')
        assert 'using Shared='+shared in native
        for call in calls:assert 'Shared::'+call+'(' in unit and 'Shared::'+call+'(' in native
    unit=(R/'src/Test/ColumnRecordNativeWriterFixture.h').read_text(encoding='utf-8');base=(R/nativefiles[0]).read_text(encoding='utf-8');ref(R/'src/Test/ColumnRecordNativeWriterFixture.h')
    for call in ('Configure','Operation','Inspect','Finish','ConfigureEnclosure','EnclosureOperation','InspectEnclosure','FinishEnclosure'):assert 'Native::'+call+'(' in unit
    for call in ('ConfigureEnclosure','EnclosureOperation','InspectEnclosure','FinishEnclosure'):assert 'Native::'+call+'(' in native
    assert 'ColumnRecordNativeWriterProbe::NativeSettled(mode)' in native and 'static Json NativeSettled(LightingMode mode)' in base
    # Native planner/trusted extra snapshots only observe real sections. The
    # shared current consumers themselves require all3 real slice publications.
    for token in ('bool current=true;for(int cy=-4;cy<=-2;++cy)current&=w.HasCurrentChunkSlicePublication({0,cy,0});','bool all_current=true;'):
        assert any(token in (R/p).read_text(encoding='utf-8') for p in nativefiles)
    logs=runpy.run_path(str(Path(__file__).with_name('n14_m05_c04_physical_ingress_verify.py')))['logs'];qualified=[];raws={}
    for row in summary['rows']:
        spec=pending[row['id']];assert all(row[k]==spec[k] for k in ('selector','profile','family')) and row['passed']
        raw=linked(row['raw']);p=linked(row['outcome']);process(p);assert p['command']==[reg['executable']['path'],*args(spec),row['raw']['path']]
        assert p['environment']=={'CUBATARIUM_FORCE_CPU':'1' if spec['profile']=='flat' else '0'};physical(raw,spec)
        gl=raw['physical_setup']['gl'] if row['family']=='g05' else raw['gl'];logs(p,dict(gl=gl))
        oldprobe=linked(old[row['id']]['artifacts'][1]);assert gl['probed'] and (gl['version'],gl['renderer'])==(oldprobe['gl']['version'],oldprobe['gl']['renderer'])
        if row['family']=='g05':assert gl['force_cpu'] is (row['profile']=='flat') and gl['backend']==('gpu_greedy' if row['profile']=='full' else 'cpu_greedy')
        qualified.append(dict(id=row['id'],family=row['family'],profile=row['profile'],verdict='PASS_SHARED_CURRENT_BODY_AND_REUSED_NATIVE_WRAPPER',shared_raw=row['raw'],shared_outcome=row['outcome'],prior_native_process=old[row['id']]['process'],prior_native_artifacts=old[row['id']]['artifacts'],native_dispatch_and_shared_source_unchanged=True,GL_version_renderer_equal=True));raws[row['id']]=raw
    controls=[]
    for family,field in [('g02','consumer'),('g03','consumer'),('g04','consumer'),('g05','consumer'),('legacy-enclosure','consumer'),('trusted','consumer')]:
        row=next(x for x in summary['rows'] if x['family']==family);bad=copy.deepcopy(raws[row['id']]);bad[field]['complete']=False
        try:physical(bad,pending[row['id']])
        except AssertionError:controls.append(family+'-lost-successor')
        else:raise AssertionError('unrejected consumer '+family)
    row=next(x for x in summary['rows'] if x['family']=='g05' and x['profile']=='full');bad=copy.deepcopy(raws[row['id']]);bad['consumer']['gpu_token']=0
    try:physical(bad,pending[row['id']])
    except AssertionError:controls.append('GPU-token-zero')
    else:raise AssertionError('unrejected fabricated GPU completion')
    row=next(x for x in summary['rows'] if x['family']=='g03');bad=copy.deepcopy(raws[row['id']]);bad['passive_requests']=1
    try:physical(bad,pending[row['id']])
    except AssertionError:controls.append('passive-allocation')
    else:raise AssertionError('unrejected passive allocation')
    updated=copy.deepcopy(table);byid={r['id']:r for r in qualified}
    for row in updated['rows']:
        if row['id'] in byid:row.update(current_disposition='REUSE_NATIVE_WRAPPER_WITH_CURRENT_AFFECTED_SHARED_GL_EXECUTION',remaining55_evidence=byid[row['id']])
    complete_table(updated['rows'])
    bad=copy.deepcopy(updated['rows']);bad.pop()
    try:complete_table(bad)
    except AssertionError:controls.append('missing-native-row')
    else:raise AssertionError('unrejected missing row')
    bad=copy.deepcopy(updated['rows']);bad[0]['current_disposition']='PENDING'
    try:complete_table(bad)
    except AssertionError:controls.append('pending-native-row')
    else:raise AssertionError('unrejected pending row')
    config=read(D/'S4_02_M05_C07_FROZEN_RELEASE_CONTRACT_2026_12_12.json');assert ref(R/'bin/config.json')['sha256']==config['original_config_sha256'] and world_fingerprint(R/config['world'])==config['source_world_sha256'] and not (R/'bin/.engine-smoke.lock').exists()
    assert source_snapshot(R)==current
    updated.update(status='PASS_ALL72_LOGICAL_NATIVE_DEPENDENCIES_CURRENT3_SHARED69_SCOPE',C07_complete=False,pending_rows=0,current_desktop_executions=3,logical_native_reuse_by_current_shared_evidence=69,remaining55_contract=reg['contract'])
    tp=D/'S4_02_M05_C07_ALL72_DISPOSITIONS_2026_12_12.json';assert not tp.exists();tp.write_text(json.dumps(updated,indent=2)+'\n',encoding='utf-8')
    result=dict(status='PASS_C07_FROZEN_RELEASE_NATIVE72_DEPENDENCY_PREACCEPTANCE',source_sha256=current['sha256'],shared_current_cases=55,current_desktop_executions=3,logical_native_reuse_by_current_shared_evidence=69,native_pending_rows=0,qualified=qualified,negative_controls=controls,disposition_table=ref(tp),reader=ref(__file__),refs=list(REFS.values()),C07_pass_candidate=True,C07_complete=False,M05_complete=False,N14_complete=False,full_S0_S6_complete=False)
    (B/'verification.json').write_text(json.dumps(result,indent=2)+'\n',encoding='utf-8');print(result['status'],len(REFS),'references',len(controls),'reader controls')
if __name__=='__main__':main()
