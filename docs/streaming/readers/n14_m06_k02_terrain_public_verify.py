"""Join six actual public admission cases with unchanged production and Release provenance."""
import copy,hashlib,json,sys
from pathlib import Path
R=Path(__file__).resolve().parents[3];B=R/'build/desktop-msvc/s4-blockmerge-source/n14-m06-k02-terrain-public-r2'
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
def public(v):
    assert v['status']=='PASS_EXISTING_PUBLIC_TERRAIN_ADMISSION_CALLER_CLOSURE_OPEN' and 'exception' not in v and v['numeric_components_complete']==4 and not v['K02_complete'] and not v['M06_complete']
    assert v['GL']['version'] and v['GL']['renderer'] and [x['id'] for x in v['cases']]==['P01','P02','P03','P04','P05','P06'] and all(x['passed'] for x in v['cases'])
    a,b,c,d,e,f=[x['detail'] for x in v['cases']];limit=a['ordinary_limit']
    assert 1<limit<=4096 and a['predecessor']==limit-1 and a['free']==1 and a['cold_prefab_voxels']==2
    assert all(a[k] for k in ('whole_rejected','creation_source_unchanged','input_preserved'))
    assert b==dict(new_columns=1,resident=limit,ordinary_limit=limit,free_after=0,actual_value=8)
    assert c==dict(two_voxels_new_columns=1,full_existing_column_allowed=True,existing_new_columns=0,resident=limit,ordinary_limit=limit)
    assert d==dict(cold_rejected=True,existing_allowed=True,actual_value=8,resident=limit,ordinary_limit=limit)
    assert e['disabled_optional_unknown'] and e['absent_optional_unknown'] and not e['closed_terrain_qualified']
    assert f['passive_queries']==8 and f['query_allocations']==0 and f['actual_preflight_refusal'] and f['refusal_attempts']>0 and f['source_and_input_preserved'] and f['honest_retry_rejection']
def main():
    assert not (B/'verification.json').exists();s=read(B/'summary.json');ref(B/'summary.json');reg=linked(s['registration']);linked(reg['contract']);assert ref(reg['driver']['path'])==reg['driver']
    failed=B.parent/'n14-m06-k02-terrain-public-r1';first=read(failed/'registration.json');ref(failed/'registration.json')
    assert ref(failed/'driver.py')['sha256']==first['driver']['sha256'] and ref(failed/'fixture.h')['sha256']==first['source']['files']['src/Test/ColumnTerrainPublicAdmissionFixture.h']
    raw=read(failed/'public-admission/raw.json');ref(failed/'public-admission/raw.json');assert raw['status']=='FAIL' and raw['exception']=='PUBLIC single-cell existing column accepted at full admission' and [x['id'] for x in raw['cases']]==['P01','P02','P03']
    ref(R/'docs/streaming/S4_02_M06_K02_TERRAIN_PUBLIC_FIXTURE_ADDENDUM_2026_12_12.json')
    current=source_snapshot(R);assert reg['source']==current
    process(read(B/'build/outcome.json'));ref(B/'build/outcome.json');assert ref(s['executable']['path'])==s['executable']
    assert len(s['rows'])==1 and s['rows'][0]['id']=='public-admission';row=s['rows'][0];process(linked(row['outcome']));v=linked(row['raw']);public(v)
    prior=reg['prior_source'];changes={p for p in set(prior['files'])|set(current['files']) if prior['files'].get(p)!=current['files'].get(p)}
    assert changes=={'src/Test/CooperativeTerrainLifecycleSourceFixture.h','src/Test/WorldOwnedStorageTest.cpp','src/Test/ColumnTerrainPublicAdmissionFixture.h'}
    for p in changes:ref(R/p)
    world='src/World/Core/World.cpp';assert current['files'][world]==prior['files'][world];text=(R/world).read_text(encoding='utf-8');ref(R/world)
    start=text.index('std::optional<size_t> UWorld::GetFreeTerrainColumnsForEdit()');end=text.index('bool UWorld::AddObject(',start);gate=text[start:end]
    for token in ('!Streaming->IsStreamingEnabled()','!streamer','!streamer->IsEnabled()','return std::nullopt','GetTerrainColumnAdmissionLimit()','limit - std::min(limit, resident)','UWorld::CanEditTerrainAt'):assert token in gate
    start=text.index('bool UWorld::PlaceObject(');end=text.index('bool UWorld::CanPlaceObject(',start);body=text[start:end]
    for token in ('ObjectLibrary->GetShared(prefab_name)','prefab->voxels.size() > *free','new_columns.size() < *free','new_columns.count(column) == 0','if (!fits)','return false;','PlaceObjectAt(BlockWorld, *BlockRegistry, *prefab, anchorWorldPos, true);'):assert token in body
    start=text.index('bool UWorld::AddObject(');end=text.index('bool UWorld::PlaceObject(',start);assert 'if (!CanEditTerrainAt(blockPos))' in text[start:end]
    fixture=(R/'src/Test/ColumnTerrainPublicAdmissionFixture.h').read_text(encoding='utf-8')
    for token in ('glfwCreateWindow(','glewInit()','glGetString(GL_VERSION)','glGetString(GL_RENDERER)','library.Load(','w.SetObjectLibrary(&library)','w.PlaceObject("two_columns",anchor)','w.PlaceObject("same_column",anchor)','w.AddObject("stone",','observation::Scope fail(0)'):assert token in fixture
    assert 'SetBeforeChunkAllocationFn' not in fixture and 'SetTerrainColumnAdmission' not in fixture
    assert 'WorldPosToBlock(BlockCenter(cold))==cold' in fixture and 'WorldPosToBlock(BlockCenter(inside))==inside' in fixture
    ref(R/'src/World/Math/GridMath.cpp')
    canonical=read(B/'canonical-summary.json');ref(B/'canonical-summary.json');process(linked(canonical['outcome']),2400)
    assert ref(canonical['executable']['path'])==canonical['executable'];provenance=linked(canonical['provenance']);validate_record(provenance,current,Path(canonical['executable']['path']));validate_record(provenance,current,R/'bin/Cubatarium.exe')
    controls=[]
    for case,key,value in [(0,'whole_rejected',False),(0,'input_preserved',False),(1,'new_columns',2),(2,'two_voxels_new_columns',2),(3,'existing_allowed',False),(4,'closed_terrain_qualified',True),(5,'query_allocations',1),(5,'refusal_attempts',0)]:
        bad=copy.deepcopy(v);bad['cases'][case]['detail'][key]=value
        try:public(bad)
        except AssertionError:controls.append(dict(case=case+1,operand=key,expected_rejection=True))
        else:raise AssertionError(key)
    result=dict(status='PASS_ACTUAL_EXISTING_PUBLIC_TERRAIN_ADMISSION_ONLY',references=list(refs.values()),negative_reader_controls=controls,
                public_cases=6,actual_ordinary_limit=v['cases'][0]['detail']['ordinary_limit'],GL=v['GL'],source_sha256=current['sha256'],production_changes=0,numeric_components_complete=4,K02_complete=False,M06_complete=False)
    (B/'verification.json').write_text(json.dumps(result,indent=2)+'\n',encoding='utf-8');print(json.dumps({k:result[k] for k in ('status','public_cases','actual_ordinary_limit','numeric_components_complete')}))
if __name__=='__main__':main()
