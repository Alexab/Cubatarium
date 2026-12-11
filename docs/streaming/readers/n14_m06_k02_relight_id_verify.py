"""Actual world ID endpoint, preserved work, synchronous fallback and frozen Release join."""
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
def endpoint(v):
    last=2**64-1
    assert v['status']=='PASS_WORLD_RELIGHT_ID_BOUNDARY_NUMERIC_JOIN_OPEN' and 'exception' not in v and not v['K02_complete'] and not v['M06_complete']
    assert [x['id'] for x in v['cases']]==['I01','I02','I03','I04','I05'] and all(x['passed'] for x in v['cases'])
    a,b,c,d,e=[x['detail'] for x in v['cases']]
    assert not a['room'] and a['query_allocations']==0 and a['counter']==last
    assert b['first_actual_id']==2 and b['last_actual_id']==last and not b['terrain_admitted'] and not b['chunk_admitted']
    assert b['counter_after']==last and b['outstanding']==2 and b['both_column_guards'] and b['original_ids_preserved']
    assert c['light_samples']==8192 and c['same_as_async_disabled'] and c['synchronous_path_completed'] and c['outstanding']==0 and c['counter_after']==last
    assert d['original_retained'] and d['counter_after']==last and d['outstanding']==0
    assert e['returned_original_retained'] and e['counter_after']==last and e['outstanding']==0
def main():
    B=H/'n14-m06-k02-relight-id-r2';assert not (B/'verification.json').exists();stages={}
    for label,folder in [('original','n14-m06-k02-relight-id-r1'),('corrected',B.name)]:
        p=H/folder;s=read(p/'summary.json');ref(p/'summary.json');reg=linked(s['registration']);linked(reg['contract']);assert ref(reg['driver']['path'])==reg['driver']
        assert ref(s['executable']['path'])==s['executable'] and ref(s['world_source']['path'])==s['world_source']
        for f in ('World.cpp','World.h'):
            assert ref(p/f)['sha256']==reg['source']['files']['src/World/Core/'+f]
        process(read(p/'build/outcome.json'));ref(p/'build/outcome.json');rows={}
        for row in s['rows']:
            process(linked(row['outcome']));rows[row['id']]=linked(row['raw'])
        stages[label]=(reg,rows,s)
    old,previous,_=stages['original'];new,rows,_=stages['corrected'];v=previous['id-boundary']
    assert v['status']=='OBSERVED_WORLD_RELIGHT_ID_WRAP' and 'exception' not in v
    assert [x['id'] for x in v['cases']]==['I01','I02','I03','I04','I05'] and all(not x['passed'] for x in v['cases'])
    a,b,c,d,e=[x['detail'] for x in v['cases']]
    assert a['room'] and b['terrain_admitted'] and b['chunk_admitted'] and b['counter_after']<2**64-1
    assert c['counter_after']==0 and c['outstanding']==1 and not c['synchronous_path_completed']
    assert d['counter_after']==0 and not d['original_retained'] and e['counter_after']==0 and not e['returned_original_retained']
    endpoint(rows['id-boundary']);assert source_snapshot(R)==new['source']
    changes={p for p in set(old['source']['files'])|set(new['source']['files']) if old['source']['files'].get(p)!=new['source']['files'].get(p)}
    assert changes=={'src/World/Core/World.cpp','src/World/Core/World.h'}
    before=(H/'n14-m06-k02-relight-id-r1/World.h').read_text(encoding='utf-8');after=(B/'World.h').read_text(encoding='utf-8')
    assert after.replace('  bool HasAsyncRelightJobIdRoom() const;\n','').replace('  bool EnqueueAsyncPlayerRelight(', '  void EnqueueAsyncPlayerRelight(')==before
    before=(H/'n14-m06-k02-relight-id-r1/World.cpp').read_text(encoding='utf-8').replace('void UWorld::EnqueueAsyncPlayerRelight(', 'bool UWorld::EnqueueAsyncPlayerRelight(')
    after=(B/'World.cpp').read_text(encoding='utf-8')
    def mask(text):
        for start,end in [('void UWorld::RelightPlayerEdit(', 'bool UWorld::CanRecoverUnlitFocusMeshes('),
                          ('bool UWorld::EnqueueAsyncPlayerRelight(', 'bool UWorld::EnqueueAsyncTerrainColumnRelight('),
                          ('DeferredRelightRetries.Drain(', 'const double miss_reserved_ms'),
                          ('// Keep the original until the builder owns a successor', 'struct ApplyPreparation')]:
            a=text.index(start);z=text.index(end,a+len(start));text=text[:a]+start+' [qualified change] '+text[z:]
        return text
    assert mask(before)==mask(after)
    assert 'return NextAsyncRelightJobId != (std::numeric_limits<uint64_t>::max)();' in after
    assert after.count('if (!HasAsyncRelightJobIdRoom())')==2
    assert 'if (!BlockRegistry || !HasAsyncRelightJobIdRoom())' in after
    assert 'if (EnqueueAsyncPlayerRelight(block_positions, min_world_y))' in after
    assert set(rows)=={'id-boundary','handoff','original-retention','original-retry'}
    for name in ('handoff','original-retention','original-retry'):
        v=rows[name];assert v['status'].startswith('PASS') and 'exception' not in v and all(x['passed'] for x in v['cases'])
    p=rows['handoff']['cases'][1]['detail'];assert p['measured_prefixes']==92 and not p['ownership_gaps'] and len(p['prefixes'])==92
    assert all(x['logical_owners']==1 and x['refusals']>0 and x['shape_preserved'] and x['credits_refunded'] for x in p['prefixes'])
    canonical=read(B/'canonical-summary.json');ref(B/'canonical-summary.json');process(linked(canonical['outcome']),2400)
    assert ref(canonical['executable']['path'])==canonical['executable']
    provenance=linked(canonical['provenance']);validate_record(provenance,new['source'],Path(canonical['executable']['path']));validate_record(provenance,new['source'],R/'bin/Cubatarium.exe')
    controls=[]
    for case,key,value in [(0,'room',True),(1,'counter_after',0),(1,'original_ids_preserved',False),(2,'same_as_async_disabled',False),(2,'light_samples',8191),(3,'original_retained',False),(4,'returned_original_retained',False)]:
        bad=copy.deepcopy(rows['id-boundary']);bad['cases'][case]['detail'][key]=value
        try:endpoint(bad)
        except AssertionError:controls.append(dict(case=case+1,operand=key,expected_rejection=True))
        else:raise AssertionError(key)
    result=dict(status='PASS_WORLD_RELIGHT_NONWRAPPING_ID_DOMAIN_ONLY',references=list(refs.values()),negative_reader_controls=controls,
                world_ID_cases=5,player_light_samples=8192,retry_refusal_prefixes=92,source_sha256=new['source']['sha256'],K02_complete=False,M06_complete=False,N14_complete=False)
    (B/'verification.json').write_text(json.dumps(result,indent=2)+'\n',encoding='utf-8')
    print(json.dumps({k:result[k] for k in ('status','world_ID_cases','retry_refusal_prefixes','K02_complete')}))
if __name__=='__main__':main()
