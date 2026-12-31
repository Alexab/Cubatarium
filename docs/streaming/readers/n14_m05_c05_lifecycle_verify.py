"""Actual queue retirement,record-vs-capture domains and Full provider handoff."""
import copy,runpy,subprocess
from pathlib import Path
ctx=runpy.run_path(str(Path(__file__).with_name('n14_m05_arithmetic_verify.py')))
gl_reader=runpy.run_path(str(Path(__file__).with_name('n14_m05_c04_physical_ingress_verify.py')))
R=ctx['R'];H=R/'build/desktop-msvc/s4-blockmerge-source';B=H/'n14-m05-c05-lifecycle-fixed-r1'
ref,read,verify,linked,outcome=(ctx[k] for k in ('ref','read','verify','linked','outcome'))

def gates(raw,fixed):
    assert raw['stage']=='operation_completed' and 'exception' not in raw and raw['operation_accepted']
    b,a,c=(raw[k] for k in ('before','after','consumer'));kind=raw['case'];profile=raw['profile']
    assert b['dependency']==b['stale_light']==1 and b['stale_target'] and b['drawable'] and b['present']
    assert b['old_voxel']==b['edited_voxel']==8 and b['old_source_current']
    assert 0<raw['physical_seconds']<=10 and 0<raw['recovery_rounds']<=8 and raw['consumer_gate']
    assert c['current'] and c['same_world_address'] and c['present'] and c['drawable']
    assert a['same_world_address'] and a['epoch']>=b['epoch']
    if kind=='cancel-keep':
        assert a['dependency']==a['stale_light']==1 and a['old_voxel']==a['edited_voxel']==8 and a['drawable']
        assert a['epoch']==b['epoch'] and a['incarnation']==b['incarnation']
    elif kind=='target-remove':
        assert a['dependency']==a['stale_light']==0 and not a['present'] and not a['drawable'] and a['old_voxel']==0
    else:
        assert a['epoch']>b['epoch'] and a['publication']==0 and not a['drawable']
        assert a['dependency']==a['stale_light']==(0 if fixed else 1)
        if kind=='cache-reset':
            assert a['incarnation']==b['incarnation'] and a['present'] and a['dirty']
            assert a['old_source_current']==b['old_source_current'] and a['old_voxel']==a['edited_voxel']==8
        else:
            assert kind=='world-replace' and not a['present'] and not a['old_source_current'] and a['old_voxel']==a['edited_voxel']==0
    if kind in ('target-remove','world-replace'):
        assert c['incarnation']!=b['incarnation'] and c['new_voxel']==8 and c['old_voxel']==c['edited_voxel']==0
    else:assert c['old_voxel']==c['edited_voxel']==8
    assert raw['provider_world_handoff']==(profile=='full' and kind in ('cache-reset','world-replace'))
    if fixed or kind in ('target-remove','cancel-keep'):
        assert raw['status'].startswith('PASS') and raw['transition_gate']
    else:assert raw['status']=='FAIL_ACTUAL_BOUNDARY_QUEUE_LIFECYCLE' and not raw['transition_gate']

def main():
    summary=read(B/'summary.json');reg=linked(summary['registration']);contract=linked(reg['contract']);verify(reg['driver'])
    assert ctx['source_snapshot'](R)==reg['source'];outcome(linked(summary['build']),1200)
    oldsummary=linked(contract['qualified_baseline']);oldreg=linked(oldsummary['registration']);outcome(linked(oldsummary['build']),1200)
    source='src/Render/Mesh/ChunkMeshCache.cpp'
    delta=[p for p in set(oldreg['source']['files'])|set(reg['source']['files']) if oldreg['source']['files'].get(p)!=reg['source']['files'].get(p)]
    assert delta==[source]
    old=subprocess.check_output(['git','show',oldreg['head']+':'+source],cwd=R).decode('utf-8').replace('\r\n','\n')
    text=(R/source).read_text(encoding='utf-8');ref(R/source)
    patch='  // Coordinate-only repair notifications belong to the retired capture epoch.\n  PendingMeshDependencyInvalidations_.clear();\n  PendingStaleLightRemeshes_.clear();\n'
    assert text.count(patch)==1 and text.replace(patch,'')==old
    assert [x['id'] for x in summary['rows']]==[x['id'] for x in oldsummary['rows']] and len(summary['rows'])==8
    qualified=[];counterexamples=[];raws=[]
    for row,oldrow in zip(summary['rows'],oldsummary['rows']):
        raw=linked(row['raw']);v=linked(row['outcome']);outcome(v,1200);verify(row['executable']);gates(raw,True)
        assert v['command']==[row['executable']['path'],'--boundary-repair-lifecycle',raw['case'],raw['profile'],row['raw']['path']]
        oldraw=linked(oldrow['raw']);oldv=linked(oldrow['outcome']);verify(oldrow['executable']);gates(oldraw,False)
        assert oldraw['before']==raw['before']
        expected_fail=raw['case'] in ('cache-reset','world-replace')
        assert oldv['exit_code']==(1 if expected_fail else 0) and not oldv['timeout'] and oldv['seconds']<=1200
        gl_reader['logs'](oldv,oldraw);gl=gl_reader['logs'](v,raw)
        if expected_fail:counterexamples.append(oldrow['raw'])
        qualified.append(dict(id=row['id'],raw=row['raw'],outcome=row['outcome'],GL=gl));raws.append(raw)
    assert len(counterexamples)==4
    canonical=read(B/'canonical-summary.json');outcome(linked(canonical['build']),2400)
    ctx['validate_record'](linked(canonical['provenance']),reg['source'],verify(canonical['executable']))
    ctx['validate_record'](linked(canonical['provenance']),reg['source'],R/'bin/Cubatarium.exe')
    negatives=[]
    for mutation in ('surviving-old-queue','discarded-live-cancel','wrong-world-incarnation','lost-consumer','missing-provider-handoff','wrong-record-domain'):
        raw=copy.deepcopy(next(x for x in raws if x['case']=='cancel-keep') if mutation=='discarded-live-cancel' else next(x for x in raws if x['case']=='world-replace' and x['profile']=='full') if mutation in ('wrong-world-incarnation','missing-provider-handoff') else next(x for x in raws if x['case']=='cache-reset'))
        try:
            if mutation=='surviving-old-queue':raw['after']['dependency']=1
            elif mutation=='discarded-live-cancel':raw['after']['stale_light']=0
            elif mutation=='wrong-world-incarnation':raw['consumer']['incarnation']=raw['before']['incarnation']
            elif mutation=='lost-consumer':raw['consumer']['current']=False
            elif mutation=='missing-provider-handoff':raw['provider_world_handoff']=False
            else:raw['after']['old_source_current']=False
            gates(raw,True)
        except AssertionError:negatives.append(dict(mutation=mutation,rejected=True))
        else:raise AssertionError('unrejected lifecycle control '+mutation)
    assert ctx['source_snapshot'](R)==reg['source']
    result=dict(status='PASS_SCOPED_C05_RESET_REPLACE_REMOVE_CANCEL8_AND_NORMAL_SUCCESSORS',contract=reg['contract'],reader=ref(__file__),source_sha256=reg['source']['sha256'],summary=ref(B/'summary.json'),qualified=qualified,counterexamples=counterexamples,negative_controls=negatives,refs=list(ctx['REFS'].values()),canonical_current_source_qualified=True,C05_complete=False,M05_complete=False,N14_complete=False,full_S0_S6_complete=False)
    p=B/'independent-verification.json';assert not p.exists();p.write_text(ctx['json'].dumps(result,indent=2)+'\n',encoding='utf-8');print(result['status'])
if __name__=='__main__':main()
