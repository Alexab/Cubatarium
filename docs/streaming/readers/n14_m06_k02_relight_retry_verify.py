"""Join actual original duplication, corrected exhaustive refusals and Release provenance."""
import copy,hashlib,json,sys
from pathlib import Path
R=Path(__file__).resolve().parents[3];H=R/'build/desktop-msvc/s4-blockmerge-source'
sys.path.insert(0,str(R/'tools'))
from engine_build_provenance import source_snapshot,validate_record
refs={}
def read(p):return json.loads(Path(p).read_text(encoding='utf-8-sig'))
def ref(p):
    p=Path(p);b=p.read_bytes();v=dict(path=str(p),bytes=len(b),sha256=hashlib.sha256(b).hexdigest());refs[str(p)]=v;return v
def linked(v):assert ref(v['path'])==v;return read(v['path'])
def process(v,limit=1200):
    assert v['exit_code']==0 and not v['timeout'] and 0<v['seconds']<=limit
    assert ref(v['stdout']['path'])==v['stdout'] and ref(v['stderr']['path'])==v['stderr']
def handoff(v,original):
    assert 'exception' not in v and not v['K02_complete'] and not v['M06_complete']
    assert [x['id'] for x in v['cases']]==['R01','R02','R03']
    a,b,c=v['cases'];n=a['detail'];p=b['detail']
    assert a['passed'] and c['passed'] and n['logical_owners']==1 and n['world_requests']==0 and n['builder_requests']==1 and n['active_guard']
    assert p['measured_prefixes']==n['attempts'] and len(p['prefixes'])==n['attempts']>0
    for i,row in enumerate(p['prefixes']):
        assert row['prefix']==i and row['refusals']>0 and row['shape_preserved'] and row['credits_refunded']
        assert row['logical_owners']==row['world_requests']+row['builder_requests']==row['exact_cancelled_requests']
    assert all(c['detail'].values())
    if original:
        assert v['status']=='OBSERVED_ACTUAL_RETRY_OWNERSHIP_GAP' and not b['passed'] and p['ownership_gaps']
        assert any(x['threw'] and x['original_retained'] and x['world_requests']==1 and x['builder_requests']==1 and x['queued_jobs']==1 for x in p['ownership_gaps'])
    else:
        assert v['status']=='PASS_ACTUAL_RETRY_HANDOFF_NUMERIC_BOUND_OPEN' and b['passed'] and not p['ownership_gaps']
        assert all(x['logical_owners']==1 for x in p['prefixes'])
def main():
    B=H/'n14-m06-k02-relight-retry-r2';assert not (B/'verification.json').exists()
    failed=H/'n14-m06-k02-relight-retry-r1'
    first=read(failed/'registration.json');ref(failed/'registration.json')
    assert ref(failed/'driver.py')['sha256']==first['driver']['sha256']
    assert ref(failed/'fixture.h')['sha256']==first['source']['files']['src/Test/ColumnRelightRetryHandoffFixture.h']
    failure=read(failed/'handoff/outcome.json');ref(failed/'handoff/outcome.json')
    assert failure['exit_code']==1 and not failure['timeout']
    raw=read(failed/'handoff/raw.json');ref(failed/'handoff/raw.json')
    assert raw['status']=='FAIL' and raw['exception']=='all observed backing freed before next epoch'
    ref(R/'docs/streaming/S4_02_M06_K02_RELIGHT_RETRY_FIXTURE_ADDENDUM_2026_12_12.json')
    stages={}
    for label,folder in [('original','n14-m06-k02-relight-retry-r1b'),('corrected',B.name)]:
        p=H/folder;s=read(p/'summary.json');ref(p/'summary.json');reg=linked(s['registration']);linked(reg['contract']);assert ref(reg['driver']['path'])==reg['driver']
        assert ref(s['executable']['path'])==s['executable'];assert ref(s['world_source']['path'])==s['world_source']
        process(read(p/'build/outcome.json'));ref(p/'build/outcome.json');rows={}
        for row in s['rows']:
            process(linked(row['outcome']));rows[row['id']]=linked(row['raw'])
        handoff(rows['handoff'],label=='original');stages[label]=(reg,rows,s)
    old,_,old_s=stages['original'];new,rows,new_s=stages['corrected']
    assert source_snapshot(R)==new['source']
    changed={p for p in set(old['source']['files'])|set(new['source']['files']) if old['source']['files'].get(p)!=new['source']['files'].get(p)}
    assert changed=={'src/World/Core/World.cpp'}
    before=Path(old_s['world_source']['path']).read_text(encoding='utf-8');after=Path(new_s['world_source']['path']).read_text(encoding='utf-8')
    start='          const auto job_id = NextAsyncRelightJobId + 1;\n';end='          return true;\n'
    a=before.index(start,before.index('DeferredRelightRetries.Drain('));z=before.index(end,a)+len(end)
    b=after.index(start,after.index('DeferredRelightRetries.Drain('));y=after.index(end,b)+len(end)
    assert before[:a]==after[:b] and before[z:]==after[y:]
    body=after[b:y];assert body.index('try_emplace(')<body.index('SubmitDeferredJob(')<body.index('indexed->second = job_id;')
    assert 'AsyncRelightColumnsInFlight[' not in body and 'if (inserted)' in body and 'catch (...)' in body
    assert set(rows)=={'handoff','original-retention','original-retry'}
    for name in ('original-retention','original-retry'):
        v=rows[name];assert v['status'].startswith('PASS') and 'exception' not in v and all(x['passed'] for x in v['cases'])
    canonical=read(B/'canonical-summary.json');ref(B/'canonical-summary.json');process(linked(canonical['outcome']),2400)
    assert ref(canonical['executable']['path'])==canonical['executable']
    validate_record(linked(canonical['provenance']),new['source'],Path(canonical['executable']['path']))
    validate_record(linked(canonical['provenance']),new['source'],R/'bin/Cubatarium.exe')
    controls=[]
    for name in ('duplicate','lost','missing-refusal','changed-request','missing-column-binding'):
        bad=copy.deepcopy(rows['handoff']);row=bad['cases'][1]['detail']['prefixes'][0]
        if name=='duplicate':row['logical_owners']=2
        elif name=='lost':row['logical_owners']=0
        elif name=='missing-refusal':row['refusals']=0
        elif name=='changed-request':row['shape_preserved']=False
        else:bad['cases'][0]['detail']['active_guard']=False
        try:handoff(bad,False)
        except AssertionError:controls.append(dict(id=name,expected_rejection=True))
        else:raise AssertionError(name)
    result=dict(status='PASS_ACTUAL_DEFERRED_RETRY_INDEX_HANDOFF_ONLY',references=list(refs.values()),negative_reader_controls=controls,
                original_ownership_gaps=stages['original'][1]['handoff']['cases'][1]['detail']['ownership_gaps'],
                corrected_prefixes=rows['handoff']['cases'][1]['detail']['measured_prefixes'],
                source_sha256=new['source']['sha256'],K02_complete=False,M06_complete=False,N14_complete=False)
    (B/'verification.json').write_text(json.dumps(result,indent=2)+'\n',encoding='utf-8')
    print(json.dumps({k:result[k] for k in ('status','corrected_prefixes','K02_complete')}))
if __name__=='__main__':main()
