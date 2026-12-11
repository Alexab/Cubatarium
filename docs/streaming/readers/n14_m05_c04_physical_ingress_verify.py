"""Join qualified approach counterexamples to the exact face fix and four effects."""
import copy,re,runpy,subprocess
from pathlib import Path
ctx=runpy.run_path(str(Path(__file__).with_name('n14_m05_arithmetic_verify.py')))
R=ctx['R'];B=ctx['B'].with_name('n14-m05-c04-physical-ingress-fixed-r2')
ref,read,verify,linked,outcome=(ctx[k] for k in ('ref','read','verify','linked','outcome'))
CASES=['approach','approach-missing','sea','sea-outside']

def preconditions(raw):
    assert raw['stage']=='operation_completed' and 'exception' not in raw
    s=raw['setup'];assert s['capture_policy_baked'] and not s['west_present'] and not s['west_known_air_absent']
    assert s['target_drawable'] and s['target_overlay_west']
    b=raw['before'];assert b['target_overlay_west'] and b['target_drawable'] and not b['target_coalesced']
    assert b['attempt_mask']==0 and b['target_queued']
    if raw['case'].startswith('approach'):
        assert b['target_queue_index']>=8
        if raw['case']=='approach':assert b['west_present'] and b['west_drawable'] and b['west_incarnation']!=b['old_west_incarnation']
        else:assert not b['west_present'] and b['east_drawable']
    else:assert b['west_present'] and not b['west_drawable']
    for k in ('before','after'):
        for field in ('data_preserved','independent_record_preserved','independent_publication_preserved'):assert raw[k][field]
    assert 0<raw['physical_seconds']<=10

def effects(raw):
    preconditions(raw);assert raw['status'].startswith('PASS') and raw['branch_gate']
    b,a=raw['before'],raw['after'];kind=raw['case']
    if kind=='approach':
        t=raw['transient_witness'];assert t['reads']>0 and t['attempt_reads']>0 and not t['wrong_peer']
        assert a['target_coalesced'] and a['west_incarnation']>0
        assert t['attempted_peer']==t['actual_west']==a['west_incarnation']
    elif kind=='approach-missing':
        assert raw['transient_witness']['attempt_reads']==0
        assert not a['target_coalesced'] and not a['attempt_mask']&1 and a['attempt_peer_incarnation']==0 and a['target_queued']
    else:assert a['target_coalesced']==(kind=='sea')
    if kind in ('approach','sea'):
        c=raw['consumer'];assert c['target_current'] and c['target_publication']>b['target_publication']
        assert not c['target_overlay_west']
        for k in ('data_preserved','independent_record_preserved','independent_publication_preserved'):assert c[k]
    else:assert raw['consumer']==dict(expected_pending=True,synthetic_completion=False)

def logs(v,raw):
    text='\n'.join(verify(v[k]).read_text(encoding='utf-8-sig') for k in ('stdout','stderr'))
    probes=re.findall(r'\[RenderBackendCaps\] probe version="([^"]+)" renderer="([^"]+)" compute=([01]) ssbo=([01]) mdi=([01])',text)
    assert len(probes)==1
    g=raw['gl'];assert g['probed'] and (g['version'],g['renderer'])==probes[0][:2]
    return dict(version=g['version'],renderer=g['renderer'],same_process=True)

def main():
    summary=read(B/'summary.json');reg=linked(summary['registration']);contract=linked(reg['contract'])
    verify(reg['driver']);amendment=linked(reg['amendment']);assert ctx['source_snapshot'](R)==reg['source']
    outcome(linked(summary['build']),1200)
    prior=linked(contract['baseline_summary']);oldreg=linked(prior['registration']);outcome(linked(prior['build']),1200)
    changed=[p for p in set(oldreg['source']['files'])|set(reg['source']['files']) if oldreg['source']['files'].get(p)!=reg['source']['files'].get(p)]
    source='src/World/Streaming/ChunkEmergeCoordinator.cpp';fixture='src/Test/BoundaryRepairPhysicalIngressFixture.h'
    assert set(changed)=={source,fixture}
    old=subprocess.check_output(['git','show',oldreg['head']+':'+source],cwd=R).decode('utf-8').replace('\r\n','\n')
    current=(R/source).read_text(encoding='utf-8');ref(R/source)
    before='              const int face = SeaSeamPeerFaceTowardPublisher(d.x, d.z);'
    after=("              // d points from this target to its neighbor, so inspect the\n"
           "              // target's face in d rather than the neighbor's opposite face.\n"
           "              const int face = ChunkMeshFaceIndexForDelta(d);")
    assert old.count(before)==1 and old.replace(before,after)==current
    # Pin the complete fixture diff as evidence and inspect its observation
    # mechanism. Production callbacks and complete real operation stay active.
    fixture_text=(R/fixture).read_text(encoding='utf-8');ref(R/fixture)
    for token in ('inline thread_local Witness *Active=nullptr;',
                  'observation::BeforeAttempt=&Read;',
                  'const auto *r=w->world->GetRenderDemandStore().Find(w->target);',
                  'w->attempted_peer=r->overlay_repair_peer_incarnation[0];',
                  'owner.TickMeshEmerge(w,pressure);',
                  'else Publish(f,west);',
                  'observation::BeforeAttempt=prior;Active=previous;'):
        assert token in fixture_text
    witness=fixture_text[fixture_text.index('inline void Read(size_t)'):fixture_text.index('struct Scope')]
    for forbidden in ('Set','TryBegin','Note','Mark','Publish','new ','push_back','Snapshot('):assert forbidden not in witness
    counterexamples={};qualified=[];fixed={};assert [x['id'] for x in summary['rows']]==CASES
    for oldrow,row in zip(prior['rows'],summary['rows']):
        assert oldrow['id']==row['id'];kind=row['id'];raw=linked(row['raw']);v=linked(row['outcome'])
        outcome(v,1200);verify(row['executable']);assert row['executable']==summary['rows'][0]['executable']
        assert v['command']==[row['executable']['path'],'--boundary-repair-physical-ingress',kind,'-1',row['raw']['path']]
        assert raw['case']==kind and raw['prefix']==-1;effects(raw);gl=logs(v,raw);fixed[kind]=(raw,v)
        oldraw=linked(oldrow['raw']);preconditions(oldraw);oldv=linked(oldrow['outcome']);verify(oldrow['executable'])
        assert not oldv['timeout'] and oldv['seconds']<=1200;logs(oldv,oldraw)
        if kind.startswith('approach'):
            assert oldv['exit_code']!=0 and oldraw['status']=='FAIL_ACTUAL_BOUNDARY_INGRESS_EFFECT' and not oldraw['branch_gate']
            if kind=='approach':assert oldraw['after']['attempt_mask']==0 and not oldraw['after']['target_coalesced']
            else:
                a=oldraw['after'];assert a['attempt_mask']&1 and a['target_coalesced'] and a['attempt_peer_incarnation']==a['east_incarnation'] and not a['west_present']
            counterexamples[kind]=oldrow['raw']
        else:outcome(oldv,1200);effects(oldraw)
        qualified.append(dict(id=kind,raw=row['raw'],outcome=row['outcome'],GL=gl))
    controls=[]
    for mutation in ('wrong-peer-identity','lost-data','missing-successor','foreign-gl','lost-unknown-input'):
        raw,v=copy.deepcopy(fixed['approach'])
        try:
            if mutation=='wrong-peer-identity':raw['after']['attempt_peer_incarnation']+=1
            elif mutation=='lost-data':raw['after']['data_preserved']=False
            elif mutation=='missing-successor':raw['consumer']['target_current']=False
            elif mutation=='lost-unknown-input':raw['setup']['west_known_air_absent']=True
            else:raw['gl']['renderer']='foreign-context';logs(v,raw)
            if mutation=='wrong-peer-identity':raw['transient_witness']['attempted_peer']+=1
            effects(raw)
        except AssertionError:controls.append(dict(mutation=mutation,rejected=True))
        else:raise AssertionError('unrejected physical ingress control '+mutation)
    canonical=read(B/'canonical-summary.json');outcome(linked(canonical['build']),2400)
    ctx['validate_record'](linked(canonical['provenance']),reg['source'],verify(canonical['executable']))
    ctx['validate_record'](linked(canonical['provenance']),reg['source'],R/'bin/Cubatarium.exe')
    assert ctx['source_snapshot'](R)==reg['source']
    result=dict(status='PASS_SCOPED_C04_ACTUAL_APPROACH_SEA4_AND_CAUSAL_FACE_FIX',contract=reg['contract'],reader=ref(__file__),source_sha256=reg['source']['sha256'],summary=ref(B/'summary.json'),canonical=ref(B/'canonical-summary.json'),qualified=qualified,counterexamples=counterexamples,negative_controls=controls,refs=list(ctx['REFS'].values()),canonical_current_source_qualified=True,allocation_refusal_ingress_qualified=False,original890_dispositions_complete=False,C04_complete=False,M05_complete=False,N14_complete=False,full_S0_S6_complete=False)
    p=B/'independent-verification.json';assert not p.exists();p.write_text(ctx['json'].dumps(result,indent=2)+'\n',encoding='utf-8');print(result['status'])
if __name__=='__main__':main()
