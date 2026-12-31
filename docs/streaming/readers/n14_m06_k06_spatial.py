from pathlib import Path
import json,sys,hashlib,subprocess
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/n14-m06-k06-spatial-r1'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_M06_K06_SPATIAL_2026_12_12.json'


from itertools import product
import runpy
sys.path.insert(0,str(r/'tools'))
from engine_build_provenance import source_snapshot,validate_record
assert __debug__
refs=[]
def pin(p):
    e=ref(p)
    refs.append(e)
    return e
def load_json(p):
    pin(p)
    return read(p)
pin(Path(__file__))
c=load_json(contract)
assert c['head']==subprocess.check_output(['git','rev-parse','HEAD'],text=True).strip()
assert pin(Path(c['m05']['path']))==c['m05'] and read(Path(c['m05']['path']))['M05_complete']
reg=load_json(b/'registration.json')
s=source_snapshot(r)
assert reg['source']==s and reg['contract']==ref(contract)
assert pin(b/'tested-world_owned_storage_test.exe')==reg['exe']
validate_record(load_json(b/'release-provenance.json'),s,r/'bin/Cubatarium.exe')
pin(b/'unit-build.log')
for name,flag in [('raw','--boundary-spatial-domain'),('envelope','--boundary-repair-envelope'),('desktop',None)]:
    result=load_json(b/(name+'.outcome.json'))
    pin(b/(name+'.log'))
    assert result['exit_code']==0
    if flag:
        assert result['command']==[reg['exe']['path'],flag,str(b/(name+'.json'))]
    else:
        assert result['command'][1:]==['-B','tools/release_build_with_provenance.py']
prior=d/'readers/n14_m05_coalescing_verify.py'
pin(prior)
runpy.run_path(str(prior))['fixed'](load_json(b/'envelope.json'))
def code(path):
    p=r/path
    pin(p)
    return p.read_text(encoding='utf-8-sig')
cache=code('src/Render/Mesh/ChunkMeshCache.cpp')
batch=cache.split('void UChunkMeshCache::QueueMeshDependencyInvalidations(')[1].split('void UChunkMeshCache::')[0]
for token in ['for (const glm::ivec3 changed_coord : changed_input_chunks)','OffsetChunkForRepair(changed_coord, {dx,dy,dz})','PendingMeshDependencyInvalidations_.try_emplace','!inserted && !light_only_dependency','QueueStaleLightRemesh(dependent_coord']:
    assert token in batch,token
for axis in ['dx','dy','dz']:
    assert f'for (int {axis} = -1; {axis} <= 1; ++{axis})' in batch
assert 'dx == 0 && dy == 0 && dz == 0' in batch
assert 'ForEachHorizontalRepairColumn(ground_chunk_coord, include_neighbors' in cache
assert code('src/World/Mesh/WorldMeshService.cpp').count('ForEachSeamedRepairSlice(ground_chunk_coord, min_y, max_y,')==2
drain=code('src/World/Streaming/ChunkEmergeCoordinator.cpp').split('void UChunkEmergeCoordinator::DrainFaceDebtRepairs(')[1].split('void UChunkEmergeCoordinator::')[0]
for token in ['RepairQueueAttemptCount(PendingFaceDebtRepairs_.size(), budget)','OffsetChunkForRepair(coord, ChunkMeshFaceNeighborDelta(face))','OffsetChunkForRepair(peer, ChunkMeshFaceNeighborDelta(neighbor_face))','PendingFaceDebtRepairs_.push_back(coord)','PendingFaceDebtRepairs_.pop_front()','world.TryNotePendingLightBeforeMesh(']:
    assert token in drain,token
assert drain.count('mesh.QueueMeshDependencyInvalidation(coord);')==2
assert drain.rindex('PendingFaceDebtRepairs_.push_back')<drain.rindex('PendingFaceDebtRepairs_.pop_front')
lo,hi=-2**31,2**31-1
expected=set(product([lo,lo+1,-1,0,hi-1,hi],[lo,-1,0,hi],[lo,lo+1,0,hi-1,hi]))
delta=list(product(range(-1,2),repeat=3))
faces=[v for v in delta if sum(map(abs,v))==1]
def neighbors(p,steps):
    for offset in steps:
        q=tuple(x+y for x,y in zip(p,offset))
        if q!=p and all(lo<=x<=hi for x in q):
            yield q
raw=load_json(b/'raw.json')
assert raw['status']=='PASS_SPATIAL_INPUTS_ONLY'
assert raw['full_signed']==9*(2**32//16)
assert raw['paused']==[2,0,2]
for row in raw['rows']:
    p=tuple(row['xyz'])
    expected.remove(p)
    dep=set(neighbors(p,delta))
    columns=len({(x,z) for x,y,z in dep})
    assert (row['columns'],row['sections'])==(columns,len(dep))
    peers=list(neighbors(p,faces))
    visits=[p,*peers]+[q for peer in peers for q in neighbors(peer,faces)]
    xz={(x,z) for x,y,z in visits}
    cols,sections,count,notifications=row['face']
    assert len(xz)<=cols<=13 and len(set(visits))<=sections<=25
    assert count==len(visits) and notifications==len(peers)+1
    if p==(hi,lo,hi):
        assert raw['front']==[1,1,2,count] and raw['drain']==[2,2,3,count+43]
    bands=[]
    for include,top in product([False,True],[-34,-33,-32,15,16,319]):
        width=(columns if include else 1) if top>=-33 else 0
        bands.append([include,top,width,width*(top//16-(-33//16)+1)])
    assert row['bands']==bands
assert not expected
save(b/'verification.json',dict(references=refs,source_sha256=s['sha256'],coordinates=len(raw['rows']),bands=sum(len(x['bands']) for x in raw['rows']),front=raw['front'],drain=raw['drain'],full_signed=raw['full_signed']))
print('PASS spatial inputs',len(raw['rows']),raw['drain'])
