from pathlib import Path
import json,sys,hashlib,subprocess
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/n14-m06-k07-ingress-r1'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_M06_K07_INGRESS_2026_12_12.json'


sys.path.insert(0,str(r/'tools'))
from engine_build_provenance import source_snapshot,validate_record
assert __debug__
refs=[]
def pin(p):
    z=ref(p)
    refs.append(z)
    return z
def get(name):
    p=b/name
    pin(p)
    return read(p)
pin(Path(__file__))
c=read(contract)
assert c['head']==subprocess.check_output(['git','rev-parse','HEAD'],text=True).strip()
assert pin(Path(c['previous']['path']))==c['previous'] and read(Path(c['previous']['path']))['K06_complete']
reg=get('registration.json')
s=source_snapshot(r)
assert reg['source']==s and reg['contract']==pin(contract)
assert pin(b/'tested-world_owned_storage_test.exe')==reg['exe']
validate_record(get('release-provenance.json'),s,r/'bin/Cubatarium.exe')
for p in b.glob('unit-build*.log'):
    pin(p)
for name,flag in [('union','--column-metadata-producer-bound'),('raw','--boundary-spatial-domain'),('context','--column-flow-source-contexts'),('desktop',None)]:
    result=get(name+'.outcome.json')
    pin(b/(name+'.log'))
    assert result['exit_code']==0
    if flag:
        assert result['command']==[reg['exe']['path'],flag,str(b/(name+'.json'))]
    else:
        assert result['command'][1:]==['-B','tools/release_build_with_provenance.py']
prev=Path(c['previous']['path'])
old=Path(read(prev)['verification']['path']).parent
assert pin(old/'verification.json')==read(prev)['verification']
for name in ['raw.json','context.json']:
    assert get(name)==read(old/name)
def code(name):
    p=r/name
    pin(p)
    return p.read_text(encoding='utf-8-sig')
stream=code('src/World/Streaming/WorldStreaming.cpp')
body=stream.split('UWorldStreaming::RecordRetirementResult UWorldStreaming::RetireUnownedColumnRecords(')[1].split('bool UWorldStreaming::TryRetireTerrainWorkForWorldReplace')[0]
order=['const size_t visit_budget = std::min(budget, size_t{32})',
       'result.deferred_visited = sweep','persistence.PublishDeferredHistoryCeiling',
       'result.related_limit = add_bounded','DeferredRelightRetries.RetireTerrainColumns',
       'result.marker_visited = sweep','persistence.PublishMarkerHistoryCeiling',
       'result.visited = sweep','!persistence.HasTerrainColumnMetadataOwner','++result.retired']
positions=[body.index(t) for t in order]
assert positions==sorted(positions)
assert 'if (!has_current_owner(column))' in body and 'remaining != 0 && count() > limit' in body
assert 'if(!owner||*owner)return true;' in stream
assert 'if (Suspended || !limit || Jobs.empty()) return result;' in code('src/World/Lighting/RelightRetryQueue.h')
assert 'ColumnRecords.Erase(ground_xz)' in code('src/World/Core/World.cpp')
code('src/World/Streaming/ColumnSweepDomain.h')
x=get('union.json')
assert x['status'].startswith('PASS') and all(t['passed'] for t in x['cases'])
assert x['retry_union']['passed'] and x['retry_union']['full_positions']==480
retry=x['sweep_retry']
assert [a[:2] for a in retry]==[[0,0],[1,0],[1,0],[1,1]] and all(a[2]>0 for a in retry)
cases=x['sweep']
assert set(cases)=={'zero','partial','complete','failed','cap'}
for key,t in cases.items():
    before,after=t['before'],t['after']
    assert len(before)==len(after)==9 and before[-1]==sum(before[:-1]) and after[-1]==sum(after[:-1])
    assert before[0]>0 and before[6]>0 and before[7]>1
    assert t['returned']==(key!='failed') and t['tightened']==(key in ('complete','cap'))
    assert 0<t['live']<=after[5]
    if t['tightened']:
        d,m=t['limits']
        assert 0<d<=m<2**64-1
        assert after[2]<=min(before[2],d) and after[3]<=min(before[3],m)
        assert after[5]==min(before[5],m)
        assert all(before[i]==after[i] for i in [0,1,4,6,7])
    else:
        assert before==after
assert cases['zero']['visits']==0 and cases['partial']['visits']==4
assert cases['zero']['before'][2:4]==[80,80]
assert cases['failed']['before'][2:4]==[80,80]
assert cases['complete']['after'][5]<cases['complete']['before'][5]
assert cases['cap']['limits'][0]-cases['complete']['limits'][0]==28
assert pin(Path(c['prior']['path']))==c['prior']
prior=read(Path(c['prior']['path']))
assert prior['cases']==cases and prior['retries']==retry
transient=x['transient']
base,joined=transient['base'],transient['joined']
assert base[:7]==joined[:7] and base[4]>0 and transient['retry_count']==96
assert joined[7]==base[7]+transient['phase']+transient['direct'] and min(transient['phase'],transient['direct'])>0
assert joined[-1]==sum(joined[:-1]) and base[-1]==sum(base[:-1])
assert all(transient[f] for f in ('birth_expired','alias_rejected','omission_rejected'))
assert cases['partial']['live']<cases['partial']['before'][5]
assert cases['complete']['visits']>4 and cases['cap']['visits']>=32
assert 'if(!deferred||*deferred)return true;' in code('src/World/Persistence/WorldPersistence.cpp')
assert 'if (limit_history)' in body and 'visit_budget&&result.related_limit!=unlimited' in body
assert 'if(!bound||covered!=31' in code('src/World/Streaming/ColumnCoarseProducerBound.h')
assert 'if(!bound||covered!=15' in code('src/World/Persistence/ColumnMetadataProducerBound.h')
assert 'ColumnRecordPhase::Upper' in (r/'src/World/Streaming/ColumnSweepDomain.h').read_text()
save(b/'verification.json',dict(transient=transient,references=refs,source_sha256=s['sha256'],cases=cases,retries=retry))
print('verified',len(refs),retry)
