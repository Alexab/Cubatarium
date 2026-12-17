from pathlib import Path
import json,sys,hashlib,subprocess
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/n14-m06-k06-owners-r1'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_M06_K06_OWNERS_2026_12_12.json'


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
assert pin(Path(c['previous']['path']))==c['previous'] and read(Path(c['previous']['path']))['coordinates']==120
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
assert source_snapshot(r)==s
save(b/'verification.json',dict(references=refs,source_sha256=s['sha256'],plan=plan,states=summary))
print('PASS boundary owners',len(summary),len(refs),plan)
