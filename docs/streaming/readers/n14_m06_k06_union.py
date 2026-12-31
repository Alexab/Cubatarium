from pathlib import Path
import json,sys,hashlib,subprocess
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/n14-m06-k06-union-r2'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_M06_K06_UNION_R2_2026_12_12.json'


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
assert pin(Path(c['previous']['path']))==c['previous'] and read(Path(c['previous']['path']))['status']=='PASS_K06_BOUNDARY_OWNER_INPUTS_ONLY'
reg=load_json(b/'registration.json')
s=source_snapshot(r)
assert reg['source']==s and reg['contract']==ref(contract)
assert pin(b/'tested-world_owned_storage_test.exe')==reg['exe']
validate_record(load_json(b/'release-provenance.json'),s,r/'bin/Cubatarium.exe')
pin(b/'unit-build.log')
for name,flag in [('raw','--boundary-spatial-domain'),('context','--column-flow-source-contexts'),('desktop',None)]:
    result=load_json(b/(name+'.outcome.json'))
    pin(b/(name+'.log'))
    assert result['exit_code']==0
    if flag:
        assert result['command']==[reg['exe']['path'],flag,str(b/(name+'.json'))]
    else:
        assert result['command'][1:]==['-B','tools/release_build_with_provenance.py']

import re
def source(name):
    p=r/name
    pin(p)
    return p.read_text(encoding='utf-8-sig')
raw=load_json(b/'raw.json')
previous=read(Path(c['previous']['path']))
old=Path(previous['verification']['path']).parent
assert pin(old/'verification.json')==previous['verification']
assert raw==load_json(old/'raw.json')
context=load_json(b/'context.json')
assert all(x['passed'] for x in context['cases']) and len(context['cases'])==8
plan=context['boundary_plan']
assert plan['sections']==plan['dirty']+plan['kick']+plan['raa']
assert plan['overlap']==4 and plan['columns']==1
assert context['relit_domain']['passed']
co=source('src/World/Streaming/ChunkEmergeCoordinator.cpp')
source('src/World/Streaming/BoundaryOwnerDomain.h')
relit=source('src/World/Core/MarkRelitInstall.cpp')
for key in ['prefer_kick_gpu','request_raa','mark_dirty_priority','mark_dirty']:
    assert f'for (const glm::ivec3 &coord : plan.{key})' in relit
assert co.count('TryCoalesceSeaSeamRemesh(')==3
heal=co.split('const int scan_r = std::min(focus_radius, 4);')[1].split('if (SoftDeferEmptyShouldApplyOwnership')[0]
assert 'sea_cy - 4; cy <= sea_cy + 2' in heal
assert heal.index('TryCoalesceSeaSeamRemesh(peer)')<heal.index('TryConsumeDirtyAdmit()')
assert 'std::clamp(LastBudget.MaxMeshSchedule, 1, 8)' in co
assert 'constexpr auto &kFaceNb = ColumnCoordinatorRecordDomain::Horizontal;' in co
assert 'for (int dy : {-1, 1})' in co and 'TrySeaSeamRemeshYRangeForPublisher(' in co
demand=source('src/World/Streaming/ChunkRenderDemand.cpp')
for field in ('peer_incarnation','peer_coverage_gen','target_light_rev'):
    assert f'overlay_repair_{field}[face] = {field}' in demand
summary={}
for name in ['approach','approach-missing','sea','sea-outside','approach-default']:
    test=load_json(b/(name+'.json'))
    result=load_json(b/(name+'.outcome.json'))
    kind='approach' if name=='approach-default' else name
    assert result['command']==[reg['exe']['path'],'--boundary-repair-physical-ingress',kind,'-1',str(b/(name+'.json'))]
    assert result['exit_code']==0 and result['forced_cpu']==(None if name=='approach-default' else '1')
    logs=''
    for ext in ['.stdout','.stderr']:
        path=b/(name+ext)
        pin(path)
        logs+=path.read_text(encoding='utf-8-sig')
    gl=test['gl']
    assert gl['probed'] and gl['version'] in logs and gl['renderer'] in logs
    assert test['branch_gate'] and test['status'].startswith('PASS') and not test['ordinary_refusals']
    before,after=test['before'],test['after']
    states=test['boundary']
    previous,absent,start,end=[states[k] for k in ('previous','absent','input','result')]
    assert absent['peer']==0 and previous['peer']==before['old_west_incarnation']
    assert previous['epoch']==absent['epoch']==start['epoch']==end['epoch']
    for state in states.values():
        dep,stale,records,n,m,seams=state['retained']
        assert n==m and state['entries']==sum(state['retained'])
        attempts=min(8,n)
        assert state['drain']==[attempts,n+int(n>0),6*attempts,18*attempts]
        columns,sections,visits,cap=state['scan']
        assert columns in (25,49,81) and (sections,visits,cap)==(7*columns,28*columns,8)
        h,v,calls,dirty=state['callback']
        assert (h,v,calls)==(4,2,8) and 0<=dirty<=16 and dirty%4==0
    for obs,state in [(before,start),(after,end)]:
        assert obs['queue_integrity'] and obs['data_preserved'] and obs['independent_publication_preserved']
        assert obs['independent_record_preserved'] and obs['world_epoch']==state['epoch']
        assert obs['west_incarnation']==state['peer'] and obs['target_incarnation']==state['target']
        assert obs['queue_size']==state['retained'][3] and obs['coalesced_count']==state['retained'][5]
        assert obs['attempt_mask']==state['attempt'][1] and obs['attempt_peer_incarnation']==state['attempt'][2]
    assert start['retained'][5]==0
    if kind=='approach':
        assert previous['peer'] and start['peer'] and previous['peer']!=start['peer']
        witness=test['transient_witness']
        assert witness['attempt_reads']>0 and not witness['wrong_peer']
        assert witness['attempted_peer']==witness['actual_west']==start['peer']
        if end['attempt'][1]&1:
            assert end['attempt'][2]==start['peer']
        assert end['retained'][5]<=start['scan'][1]
    if kind=='approach-missing':
        assert not start['peer'] and not end['attempt'][1]&1 and after['target_queued']
    if kind.startswith('sea'):
        assert end['retained'][5]<=start['callback'][2]
    if kind in ('sea','approach'):
        assert test['consumer']['target_current'] and test['consumer']['target_publication']>before['target_publication']
    else:
        assert test['consumer']['expected_pending'] and not test['consumer']['synthetic_completion']
    summary[name]=states

# Independent coordinate arithmetic, with no discount for identical batches.
def add(*rows):
    assert all(len(t)==5 and all(0<=x<2**64 for x in t) for t in rows)
    return list(map(sum,zip(*rows)))
joint=context['boundary_union']
n=joint['batch_size']
assert n==4 and joint['dual']==[18*n]+[52*n]*4
assert joint['plan']==[1+plan['columns'],1+plan['sections'],1+plan['sections'],0,0]
assert joint['joined']==add(joint['plan'],joint['dual'],[1]*5,[27,27,27,0,0])
source('src/World/Streaming/BoundaryProjection.h')
cache=source('src/Render/Mesh/ChunkMeshCache.cpp')
assert 'ForEachChunkRepairSlice(min_cy, max_cy,' in cache
assert 'PendingMeshDependencyInvalidations_.try_emplace' in cache and 'QueueStaleLightRemesh(dependent_coord' in cache
assert 'overlay_repair_target_light_rev[face] == target_light_rev' in demand
assert 'OffsetChunkForRepair(peer, ChunkMeshFaceNeighborDelta(neighbor_face))' in co
assert 'world.TryNotePendingLightBeforeMesh(' in co
checks={}
for kind,route in [('peer-remove','--boundary-repair-surviving-lifecycle'),('world-replace','--boundary-repair-lifecycle')]:
    for profile in ['flat','full']:
        name=kind+'-'+profile
        x=load_json(b/(name+'.json'))
        result=load_json(b/(name+'.outcome.json'))
        assert result==dict(exit_code=0,command=[reg['exe']['path'],route,kind,profile,str(b/(name+'.json'))],forced_cpu='1' if profile=='flat' else None)
        logs=''
        for ext in ['.stdout','.stderr']:
            path=b/(name+ext)
            pin(path)
            logs+=path.read_text(encoding='utf-8-sig')
        assert x['gl']['probed'] and all(x['gl'][k] in logs for k in ['renderer','version'])
        assert x['case']==kind and x['profile']==profile and x['status'].startswith('PASS')
        assert x['transition_gate'] and x['consumer_gate'] and 0<x['physical_seconds']<=10
        a=x['projection']
        assert a['rejected_stale']
        total=[1,1,1,0,0]
        for phase,label in [('before','before'),('absent','after'),('restored','consumer')]:
            t=a[phase]
            real=x[label]
            assert t['epoch']==real['epoch']
            retained=t['retained']
            assert retained[0]==retained[1]>=sum(retained[3:]) and retained[2]==0
            if kind=='world-replace':
                assert t['target']==real['incarnation']
                assert retained[3:]==[real['dependency'],real['stale_light']]
            else:
                for key in ['target','peer']:
                    assert t[key]==real[key]['incarnation']
                assert all(real[k] for k in ['independent_current','independent_data','independent_publication'])
                for idx,field in enumerate(['dependency','stale_light']):
                    assert retained[3+idx]>=sum(real[key][field] for key in ['target','peer'])
            assert t['total']==add(*(t[k] for k in ['retained','drain','approach','callbacks']))
            assert t['approach'] in [[29*m,35*m,35*m,0,0] for m in [25,49,81]]
            assert t['callbacks'] in [[26+z,50+z,86+z,16,0] for z in range(10,27,4)]
            total=add(total,t['total'])
        assert total==a['overlap']
        key='peer' if kind=='peer-remove' else 'target'
        assert a['before'][key] and a['absent'][key]==0 and a['restored'][key] and a['restored'][key]!=a['before'][key]
        if kind=='world-replace':
            assert a['before']['epoch']<a['absent']['epoch']==a['restored']['epoch']
            assert not x['after']['old_source_current'] and x['provider_world_handoff']==(profile=='full')
        else:
            assert a['before']['epoch']==a['absent']['epoch']==a['restored']['epoch']
            assert x['consumer']['new_peer_data']==8 and x['consumer']['peer_data']==0
        checks[name]=dict(overlap=total,old=a['before'][key],current=a['restored'][key],epoch=a['restored']['epoch'])
        if kind=='peer-remove' and profile=='full':
            target=x['consumer']['target']
            assert target['current'] and target['binding_epoch']==a['restored']['epoch']
            stamps={tuple(row['coord']):row['incarnation'] for row in target['binding_stamps']}
            assert stamps[(-1,-3,0)]==a['restored']['peer'] and stamps[(0,-3,0)]==a['restored']['target']
assert pin(Path(c['prior']['path']))==c['prior']
whole=context['boundary_complete']
low,high,sea=whole['profile']
g=whole['grounds']
bottom=max(low,sea-16)
top=min(high,sea+32)
slices=max(0,top//16-bottom//16+1)
assert g==3 and whole['empty']==[g,g*(1+slices),g*(1+slices),0,0]
assert whole['batch']==add(whole['empty'],[n,8*n,8*n,0,0])
frame=whole['frame']
assert frame['total']==add(*(frame[k] for k in ['retained','drain','approach','callbacks']))
assert whole['upper']==add(joint['joined'],whole['batch'],frame['total'],[1,1,1,0,0])
assert 'for (const glm::ivec2 &g : primary_grounds)' in relit and 'MeshRevisionBumpReason::RelitOrphanGround' in relit
assert source_snapshot(r)==s
save(b/'verification.json',dict(references=refs,source_sha256=s['sha256'],joint=joint,whole=whole,transitions=checks,physical=list(summary)))
print('PASS',len(refs),checks)
