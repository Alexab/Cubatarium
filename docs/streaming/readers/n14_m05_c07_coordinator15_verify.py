"""Property-specific coordinator15 join: current app O37, shared body reuse14."""
import copy,hashlib,json,runpy,subprocess,sys
from pathlib import Path
R=Path(__file__).resolve().parents[3];H=R/'build/desktop-msvc/s4-blockmerge-source';D=R/'docs/streaming';B=H/'n14-m05-c07-coordinator15-r1';REFS={}
sys.path.insert(0,str(R/'tools'))
from engine_build_provenance import source_snapshot,validate_record
def ref(p):
    p=Path(p);b=p.read_bytes();v=dict(path=str(p.resolve()),sha256=hashlib.sha256(b).hexdigest(),bytes=len(b));REFS[v['path']]=v;return v
def read(p):ref(p);return json.loads(Path(p).read_text(encoding='utf-8-sig'))
def verify(v):assert ref(v['path'])==v,v['path'];return Path(v['path'])
def linked(v):return read(verify(v))
def outcome(v,code=0,limit=1200):
    assert v['exit_code']==code and not v['timeout'] and 0<v['seconds']<=limit
    verify(v['stdout']);verify(v['stderr'])
def recovery(v):
    assert v['status']=='PASS_ORIGINAL_REJECTIONS2_NORMAL_RECOVERY_CONTROLS_REFUSALS60_NATIVE_OPEN' and 'exception' not in v
    assert [x['selected_case'] for x in v['cases']]==[45,46]
    for row in v['cases']:
        assert row['strict_original_rejection_complete'] and 0<row['physical_seconds']<=10
        c=row['consumer'];assert c['complete'] and c['source_before_node'] and c['accepted_data_after_maintenance'] and 0<c['rounds']<=32
        # Capture.data_preserved also requires no new independent publication;
        # normal maintenance may legitimately republish that current chunk.
        # Use the original native recovery's actual retained-data operands.
        a=c['after'];assert a['accepted_record_preserved'] and a['target_current'] and a['publisher_current'] and a['publisher_drawable']
        data=c['stages'][-1]['data_after'];assert data['target_voxel']==data['corner_voxel']==8
        assert all(data[k] for k in ('corner_record_same','corner_voxels_ready','corner_current','corner_inputs_current'))
        assert data['corner_publication']>=data['corner_expected_publication']>0
        assert a['target_publication']>row['before']['target_publication'] and a['target_wait']==0
        assert c['before_owner']['incarnation']==c['after_owner']['incarnation'] and c['before_owner']['world_epoch']==c['after_owner']['world_epoch']
def membership(rows):
    assert len(rows)==len({r['id'] for r in rows})==15
    assert {r['id'] for r in rows}=={'coordinator-O'+str(i) for i in range(37,52)}
    for row in rows:
        assert row['selected']==int(row['id'].split('O')[-1])-1 and row['profile']==('full' if row['selected']==36 else 'flat')
        assert row['disposition']==('PASS_CURRENT_DESKTOP_GL43_EXECUTION' if row['selected']==36 else 'REUSE_LOGICAL_NATIVE_BRANCH_BY_CURRENT_SHARED_FUNCTION_PROOF')
        assert row['shared_current'] and row['source_closure'] and row['GL_join']
def main():
    assert not (B/'verification.json').exists()
    reg=read(B/'registration.json');linked(reg['contract']);verify(reg['driver']);linked(reg['prior']);verify(reg['executable']);current=source_snapshot(R);assert current==reg['source']
    c07=read(H/'n14-m05-c07-frozen-r1/independent-verification.json');assert c07['source_sha256']==current['sha256'] and c07['current_native_cases']==2
    for x in c07['refs']:verify(x)
    cp04=D/'S4_02_M05_C04_COMMITTED_ACCEPTANCE_2026_12_12.json';receipt04=read(cp04);assert receipt04['C04_complete'];proof04=linked(receipt04['verification'])
    c05=read(D/'S4_02_M05_C05_COMMITTED_ACCEPTANCE_2026_12_12.json');proof05=linked(c05['verification']);assert proof05['all_C05_gates_pass'] and proof05['retry_C04_reused_by_exact_no_reset_dependency']
    d03=read(H/'n14-m05-c04-current-dependency-r1/summary.json');d03reg=linked(d03['registration'])
    affected=read(H/'n14-m05-c04-affected356-r1/summary.json');affectedreg=linked(affected['registration']);assert d03reg['source']==affectedreg['source']
    pipeline={r['index']:r for r in affected['positives'] if r['family']=='physical' and r['index'] in (36,37)};assert set(pipeline)=={36,37}
    coverage={r['index']:r for r in d03['rows']};assert set(coverage)==set(range(38,51))
    # All selected actual shared bodies match the already accepted C04 source.
    closure=['src/Test/Native/CoordinatorPipelineWriterCases.h','src/Test/Native/CoordinatorCoverageWriterCases.h','src/Test/Native/CoordinatorPhysicalWriterCases.h','src/Test/Native/ColumnRecordWriterCases.h','src/Test/CoordinatorPipelineWriterFixture.h','src/Test/CoordinatorCoverageWriterFixture.h','src/Test/CoordinatorPhysicalWriterFixture.h','src/World/Streaming/ChunkEmergeCoordinator.cpp','src/World/Mesh/WorldMeshService.cpp']
    for p in closure:
        assert current['files'][p]==d03reg['source']['files'][p],p;ref(R/p)
        if p.startswith('src/Test/'):
            text=(R/p).read_text(encoding='utf-8')
            for name in ('MarkAllDirty(', 'MarkAllDirtyFromWorld(', 'RebuildAll(', 'RebuildBlockMesh(', 'MarkChunksContainingBlockIds('):assert name not in text
    cache='src/Render/Mesh/ChunkMeshCache.cpp';patch='  // Coordinate-only repair notifications belong to the retired capture epoch.\n  PendingMeshDependencyInvalidations_.clear();\n  PendingStaleLightRemeshes_.clear();\n'
    text=(R/cache).read_text(encoding='utf-8');oldcache=subprocess.check_output(['git','show',d03reg['head']+':'+cache],cwd=R).decode().replace('\r\n','\n');assert text.count(patch)==1 and text.replace(patch,'')==oldcache;ref(R/cache)
    # No full source equality is asserted for M05 arithmetic/coalescing. Those
    # actual changed functions were executed by C04 shared producer/consumers.
    oldsummary=read(H/'b05-current-native15-r2/summary.json');oldrecord=linked(oldsummary['provenance']);validate_record(oldrecord,oldrecord['source'],verify(oldsummary['executable']))
    oldreader=runpy.run_path(str(Path(__file__).with_name('b05_native15_verify.py')));ref(Path(__file__).with_name('b05_native15_verify.py'))
    native_current=read(H/'n14-m05-c07-o37-r1/summary.json');newreg=linked(native_current['registration']);linked(newreg['contract']);verify(newreg['driver']);assert newreg['source']==current
    newrecord=linked(newreg['provenance']);validate_record(newrecord,current,verify(newreg['executable']));validate_record(newrecord,current,R/'bin/Cubatarium.exe')
    newreader=runpy.run_path(str(Path(__file__).with_name('b05_native15_verify.py')));newreader['assess'].__globals__['BASE']=H/'n14-m05-c07-o37-r1';newreader['assess'](native_current['row'],newrecord)
    for row in (native_current['row'],*oldsummary['rows']):
        for key in ('process','restoration'):linked(row[key])
        p=linked(row['process']);verify(p['stdout']);verify(p['stderr'])
        for value in row['artifacts']:linked(value)
    # Native wrappers and app context selection are untouched by M05. The only
    # coverage fixture edits adapt the observational set key and add an unused
    # method declaration,exactly;all native operation/recovery bodies unchanged.
    def historical(p):return subprocess.check_output(['git','show',oldsummary['head']+':'+p],cwd=R).decode().replace('\r\n','\n')
    for p in ('src/App/Platform/ColumnRecordWritersProbe.h','src/App/Platform/WindowManager.cpp','src/Test/Native/CoordinatorPipelineWriterCases.h'):
        assert (R/p).read_text(encoding='utf-8')==historical(p);ref(R/p)
    cov=(R/closure[1]).read_text(encoding='utf-8')
    inverse=cov.replace('  static Json RunBoundaryIngress(const std::string &kind,int prefix);\n','').replace('    s.target_coalesced=Owner(w).SeaSeamRemeshCoalesceCols.count(f.target)!=0;','    // The target is exactly(0,0,0);its production packed coalescing key is512.\n    s.target_coalesced=Owner(w).SeaSeamRemeshCoalesceCols.count(uint64_t{512})!=0;')
    assert inverse==historical(closure[1]) and 'const glm::ivec3 target{0},retained{2,2,2};' in cov
    nativepipe=(R/closure[0]).read_text(encoding='utf-8');unitpipe=(R/'src/Test/CoordinatorPipelineWriterFixture.h').read_text(encoding='utf-8')
    unitcov=(R/'src/Test/CoordinatorCoverageWriterFixture.h').read_text(encoding='utf-8')
    for name in ('Configure(f,selected)','Operation(f)','OperationComplete(f,','Finish(f)'):
        assert name in nativepipe and 'Shared::'+name in unitpipe
    for name in ('Configure(f,selected)','Operation(f)','OperationComplete(f)','Finish(f)'):
        assert name in cov and 'Shared::'+name in unitcov
    assert 'RecoverRejectedShared(f,observation)' in cov and 'Shared::RecoverRejectedShared(f,recovery)' in unitcov
    assert 'Shared::Configure(f,selected);' in unitcov and 'row["strict_original_rejection_complete"]=Shared::OperationComplete(f);' in unitcov
    # Witness hook is observational:coverage reads only source/Find and updates
    # counts;accepted C06 independently exercises passive reads under refusal.
    start=unitcov.index('  static void Observe(size_t bytes) noexcept');end=unitcov.index('  struct Scope',start);watch=unitcov[start:end]
    assert 'records.ReadBirthSource()' in watch and 'records.Find(' in watch
    for mutation in ('GetOrCreate','SetBlock','NoteDemand','MarkDirty','Rebuild','push_back','make_shared'):assert mutation not in watch
    raw_recovery=read(B/'raw.json');recovery(raw_recovery);out=read(B/'outcome.json');outcome(out)
    correction=read(B/'reader-correction.json');assert correction['original_reader_sha256']==ref(B/'reader-original-strict-publication.py')['sha256']
    assert out['command']==[reg['executable']['path'],'--column-coordinator-coverage-recovery-controls',str(B/'raw.json')] and out['environment']=={'CUBATARIUM_FORCE_CPU':'1'}
    logs=runpy.run_path(str(Path(__file__).with_name('n14_m05_c04_physical_ingress_verify.py')))['logs']
    coverage_check=runpy.run_path(str(Path(__file__).with_name('n14_m05_c04_current_baseline_verify.py')))['coverage']
    logs(out,raw_recovery);rows=[]
    for oldrow in oldsummary['rows']:
        selected=oldreader['assess'](oldrow,oldrecord)-1;entry=(pipeline if selected<38 else coverage)[selected];raw=linked(entry['raw']);o=linked(entry['outcome']);outcome(o)
        if selected>=38:coverage_check(raw,selected)
        else:
            assert raw['selected_case']==selected and raw['selected_prefix']==-1 and raw['source_before_node'] and raw['foreign_requests']==0 and raw['consumer']['complete'] and 'exception' not in raw and raw['status'].startswith('PASS') and 0<raw['physical_seconds']<=10
            assert raw['consumer']['data_preserved'] and raw['consumer']['current'] and raw['consumer']['inputs_current'] and raw['consumer']['publication']>raw['before']['publication']
            if selected==36:assert raw['operation_kicks']>0 and raw['operation']['pending_gpu'] and raw['consumer']['gpu_live_draw'] and raw['consumer']['gpu_token']>0
            else:assert raw['gl']['force_cpu'] and not raw['consumer']['gpu_live_draw']
        logs(o,raw);oldraw=linked(oldrow['artifacts'][1]);assert raw['gl']['renderer']==oldraw['gl']['renderer'] and raw['gl']['version']==oldraw['gl']['version']
        if selected in (45,46):assert any(c['selected_case']==selected for c in raw_recovery['cases'])
        rows.append(dict(id=oldrow['case'],selected=selected,profile=oldrow['profile'],disposition='PASS_CURRENT_DESKTOP_GL43_EXECUTION' if selected==36 else 'REUSE_LOGICAL_NATIVE_BRANCH_BY_CURRENT_SHARED_FUNCTION_PROOF',prior_process=oldrow['process'],prior_artifacts=oldrow['artifacts'],shared_current=entry,source_closure=True,GL_join=True,current_desktop=native_current['row']['process'] if selected==36 else None))
    membership(rows);controls=[]
    for name in ('missing-row','wrong-profile','lost-shared-source','wrong-GL','wrong-disposition'):
        bad=copy.deepcopy(rows)
        if name=='missing-row':bad.pop()
        elif name=='wrong-profile':bad[1]['profile']='full'
        elif name=='lost-shared-source':bad[1]['source_closure']=False
        elif name=='wrong-GL':bad[1]['GL_join']=False
        else:bad[1]['disposition']='PENDING'
        try:membership(bad)
        except AssertionError:controls.append(name)
        else:raise AssertionError('reader accepted altered '+name)
    bad=copy.deepcopy(raw_recovery);bad['cases'][0]['consumer']['after']['target_current']=False
    try:recovery(bad)
    except AssertionError:controls.append('lost-recovery-current-successor')
    else:raise AssertionError('reader accepted lost recovery')
    table=read(D/'S4_02_M05_C07_NATIVE_DEPENDENCY_TABLE_2026_12_12.json');byid={r['id']:r for r in rows}
    for row in table['rows']:
        if row['id'] in byid:row.update(current_disposition=byid[row['id']]['disposition'],coordinator15_evidence=byid[row['id']])
    assert sum(r['current_disposition'].startswith('PENDING') for r in table['rows'])==55
    table.update(status='CURRENT3_PLUS_EXACT_LOGICAL_REUSE14_OTHER55_PENDING',coordinator15_contract=reg['contract'],coordinator15_recovery=ref(B/'raw.json'),C07_complete=False)
    tp=D/'S4_02_M05_C07_COORDINATOR15_DISPOSITIONS_2026_12_12.json';assert not tp.exists();tp.write_text(json.dumps(table,indent=2)+'\n',encoding='utf-8')
    assert source_snapshot(R)==current
    output=dict(status='PASS_C07_COORDINATOR15_CURRENT_O37_SHARED14_AND_RECOVERY2_SCOPE',source_sha256=current['sha256'],coordinator_rows=rows,current_desktop_total=3,reused_logical_rows=14,native_pending_dependency_rows=55,negative_controls=controls,disposition_table=ref(tp),reader=ref(__file__),refs=list(REFS.values()),C07_complete=False,M05_complete=False,N14_complete=False,full_S0_S6_complete=False)
    (B/'verification.json').write_text(json.dumps(output,indent=2)+'\n',encoding='utf-8');print(output['status'],len(REFS),'references',len(controls),'reader controls')
if __name__=='__main__':main()
