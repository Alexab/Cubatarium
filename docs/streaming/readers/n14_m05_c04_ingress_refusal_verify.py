"""All282 real denial prefixes,accepted owner identity and normal physical recovery."""
import copy,runpy
from pathlib import Path
base=runpy.run_path(str(Path(__file__).with_name('n14_m05_c04_physical_ingress_verify.py')))
ctx=base['ctx'];R=ctx['R'];B=ctx['B'].with_name('n14-m05-c04-ingress-refusal-r1')
ref,read,verify,linked,outcome=(ctx[k] for k in ('ref','read','verify','linked','outcome'))

def gates(raw,spec):
    assert raw['case']==spec['case'] and raw['prefix']==spec['prefix']
    assert raw['stage']=='operation_completed' and raw['status'].startswith('PASS') and 'exception' not in raw
    assert raw['ordinary_refusals']>0 and raw['attempts']>spec['prefix']
    assert len(raw['request_sizes'])==raw['attempts']==raw['transient_witness']['reads']
    assert raw['request_sizes'][:spec['prefix']+1]==spec['original_requests']
    assert raw['recovery_complete'] and 0<raw['recovery_rounds']<=8 and 0<raw['physical_seconds']<=10
    b,a,c=(raw[k] for k in ('before','after','consumer'))
    assert b['target_queued'] and b['target_overlay_west'] and b['target_drawable']
    for state in (b,a,c):
        for field in ('data_preserved','target_record_preserved','independent_record_preserved','independent_publication_preserved','queue_integrity'):assert state[field]
        for field in ('world_epoch','target_incarnation','west_incarnation'):assert state[field]==b[field]
    assert a['target_queued'] or a['target_dirty'] or a['target_raa'] or a['target_live'] or a['target_current']
    assert c['target_current'] and not c['target_overlay_west'] and c['target_publication']>b['target_publication']
    if spec['case']=='sea':
        p=raw['publisher_owner_after_recovery'];assert p['current'] and p['accepted_work_owned'] and c['west_drawable']
        assert p['world_epoch']==b['world_epoch'] and p['incarnation']==b['west_incarnation']
    return dict(real_refusal=True,exact_request_prefix=True,data_and_identity=True,executable_owner=True,normal_current_successor=True)

def main():
    summary=read(B/'summary.json');assert summary['status']=='EXECUTED_ALL282_REQUIRES_INDEPENDENT_JOIN'
    reg=linked(summary['registration']);verify(reg['driver']);q=linked(reg['calibration'])
    assert ctx['source_snapshot'](R)==reg['source']==q['source']
    for x in q['refs']:verify(x)
    expected={(x['id'],p) for x in q['membership'] for p in x['cutoffs']}
    assert len(expected)==len(summary['rows'])==len(reg['membership'])==282
    seen=set();qualified=[];controls=[];raws=[];partial=dict(coalesced_before_recovery=0,propagated_allocation_exception=0,publisher_delivery_retained=0)
    for spec,row in zip(reg['membership'],summary['rows']):
        assert row['id']==spec['id'] and row['passed'];key=spec['case'],spec['prefix'];assert key in expected and key not in seen;seen.add(key)
        verify(spec['executable']);positive=linked(spec['positive']);assert spec['original_requests']==positive['request_sizes'][:spec['prefix']+1]
        v=linked(row['outcome']);outcome(v,1200)
        assert v['command']==[spec['executable']['path'],'--boundary-repair-physical-ingress',spec['case'],str(spec['prefix']),row['raw']['path']]
        raw=linked(row['raw']);checks=gates(raw,spec);gl=base['logs'](v,raw)
        partial['coalesced_before_recovery']+=bool(raw['after']['target_coalesced'])
        partial['propagated_allocation_exception']+=bool(raw['bad_alloc_propagated'])
        owner=raw['publisher_owner_after_refusal'];partial['publisher_delivery_retained']+=bool(owner['synchronous_delivery'] or owner['resident_deferred'] or owner['baked_followup'] or owner['publication_notice_stages'])
        qualified.append(dict(id=spec['id'],raw=row['raw'],outcome=row['outcome'],GL=gl,gates=checks))
        raws.append((spec,raw,v))
    assert seen==expected
    for mutation in ('missing-refusal','wrong-request','lost-queue','foreign-incarnation','lost-successor','lost-publisher','foreign-gl'):
        spec,raw,v=copy.deepcopy(next(x for x in raws if x[0]['case']=='sea') if mutation=='lost-publisher' else raws[0])
        try:
            if mutation=='missing-refusal':raw['ordinary_refusals']=0
            elif mutation=='wrong-request':raw['request_sizes'][spec['prefix']]+=1
            elif mutation=='lost-queue':raw['after']['queue_integrity']=False
            elif mutation=='foreign-incarnation':raw['after']['target_incarnation']+=1
            elif mutation=='lost-successor':raw['consumer']['target_current']=False
            elif mutation=='lost-publisher':raw['publisher_owner_after_recovery']['current']=False
            else:raw['gl']['renderer']='foreign-context';base['logs'](v,raw)
            gates(raw,spec)
        except AssertionError:controls.append(dict(mutation=mutation,rejected=True))
        else:raise AssertionError('unrejected actual refusal control '+mutation)
    assert ctx['source_snapshot'](R)==reg['source']
    result=dict(status='PASS_SCOPED_C04_REAL_INGRESS_ALL282_REFUSALS_NORMAL_RECOVERY',registration=ref(B/'registration.json'),reader=ref(__file__),source_sha256=reg['source']['sha256'],summary=ref(B/'summary.json'),qualified=qualified,partial_admission_observations=partial,negative_controls=controls,refs=list(ctx['REFS'].values()),canonical_current_source_qualified=False,all282_refusals_executed=True,original890_dispositions_complete=False,C04_complete=False,M05_complete=False,N14_complete=False,full_S0_S6_complete=False)
    p=B/'independent-verification.json';assert not p.exists();p.write_text(ctx['json'].dumps(result,indent=2)+'\n',encoding='utf-8');print(result['status'])
if __name__=='__main__':main()
