"""Finite real request membership with unchanged four physical ingress effects."""
import copy,runpy
from pathlib import Path
base=runpy.run_path(str(Path(__file__).with_name('n14_m05_c04_physical_ingress_verify.py')))
ctx=base['ctx'];R=ctx['R'];B=ctx['B'].with_name('n14-m05-c04-ingress-refusal-calibration-r1')
ref,read,verify,linked,outcome=(ctx[k] for k in ('ref','read','verify','linked','outcome'))

def requests(raw,expected=None):
    assert raw['prefix']==-1 and raw['ordinary_refusals']==0 and not raw['bad_alloc_propagated']
    assert len(raw['request_sizes'])==raw['attempts'] and all(x>0 for x in raw['request_sizes'])
    assert raw['transient_witness']['reads']==raw['attempts']
    if expected is not None:assert raw['attempts']==expected

def projection(old,new):
    for k,v in old.items():
        assert k in new
        if isinstance(v,dict):projection(v,new[k])
        else:assert v==new[k],k

def main():
    summary=read(B/'summary.json');reg=linked(summary['registration']);c=linked(reg['contract']);verify(reg['driver'])
    assert ctx['source_snapshot'](R)==reg['source'];outcome(linked(summary['build']),1200)
    accepted=linked(c['accepted_ingress_receipt']);oldproof=linked(c['accepted_verification']);assert accepted['verification']==c['accepted_verification']
    prior=linked(oldproof['summary']);oldreg=linked(prior['registration'])
    changed=[p for p in set(oldreg['source']['files'])|set(reg['source']['files']) if oldreg['source']['files'].get(p)!=reg['source']['files'].get(p)]
    assert changed==['src/Test/BoundaryRepairPhysicalIngressFixture.h']
    oldrows={x['id']:x for x in prior['rows']};expected={x['id']:x['expected_requests'] for x in c['calibration']}
    assert [x['id'] for x in summary['rows']]==base['CASES'];qualified=[];membership=[];raws=[]
    for row in summary['rows']:
        raw=linked(row['raw']);v=linked(row['outcome']);outcome(v,1200);verify(row['executable'])
        assert v['command']==[row['executable']['path'],'--boundary-repair-physical-ingress',row['id'],'-1',row['raw']['path']]
        assert raw['case']==row['id'];base['effects'](raw);requests(raw,expected.get(row['id']));gl=base['logs'](v,raw)
        old=linked(oldrows[row['id']]['raw'])
        for key in ('setup','before','after','consumer','transient_witness'):projection(old[key],raw[key])
        for key in ('before','after'):
            assert raw[key]['queue_integrity'] and raw[key]['target_record_preserved']
            assert raw[key]['world_epoch']==raw['before']['world_epoch'] and raw[key]['target_incarnation']==raw['before']['target_incarnation']
        qualified.append(dict(id=row['id'],raw=row['raw'],outcome=row['outcome'],GL=gl))
        if row['id'] in expected:
            membership.append(dict(id=row['id'],positive=row['raw'],executable=row['executable'],requests=raw['request_sizes'],cutoffs=list(range(expected[row['id']]))))
        raws.append(raw)
    assert sum(len(x['cutoffs']) for x in membership)==282
    controls=[]
    for mutation in ('missing-request','nonpositive-request','unreported-refusal','wrong-count'):
        bad=copy.deepcopy(raws[0])
        try:
            if mutation=='missing-request':bad['request_sizes'].pop()
            elif mutation=='nonpositive-request':bad['request_sizes'][0]=0
            elif mutation=='unreported-refusal':bad['ordinary_refusals']=1
            else:bad['attempts']+=1
            requests(bad,231)
        except AssertionError:controls.append(dict(mutation=mutation,rejected=True))
        else:raise AssertionError('unrejected calibration control '+mutation)
    assert ctx['source_snapshot'](R)==reg['source']
    result=dict(status='PASS_SCOPED_C04_REAL_INGRESS_REQUEST_MEMBERSHIP282',contract=reg['contract'],reader=ref(__file__),source=reg['source'],summary=ref(B/'summary.json'),membership=membership,qualified=qualified,negative_controls=controls,refs=list(ctx['REFS'].values()),canonical_current_source_qualified=False,all282_refusals_executed=False,C04_complete=False,M05_complete=False,N14_complete=False,full_S0_S6_complete=False)
    p=B/'independent-verification.json';assert not p.exists();p.write_text(ctx['json'].dumps(result,indent=2)+'\n',encoding='utf-8');print(result['status'])
if __name__=='__main__':main()
