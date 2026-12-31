from pathlib import Path
import json,sys,hashlib,subprocess
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/n14-m06-k05-reconcile-r1'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_M06_K05_RECONCILE_2026_12_12.json'


import re
sys.path.insert(0,str(r/'tools'))
from engine_build_provenance import source_snapshot,validate_record
assert __debug__
c=read(contract)
old=Path(c['source']['path']).parent
v=read(old/'verification.json')
refs=[ref(contract),ref(Path(__file__)),c['source'],c['witness'],*v['references']]
assert read(old/'postcommit-witness.json')['head']==c['head']
for e in refs:
    assert ref(Path(e['path']))==e,e
snap=source_snapshot(r)
assert snap['sha256']==v['source_sha256']
validate_record(read(old/'release-provenance.json'),snap,r/'bin/Cubatarium.exe')
def route(name):
    p=old/(name+'.json')
    assert ref(p) in refs
    return read(p)
stream=r/'src/World/Streaming'
src=(stream/'ColumnRecordBirthSource.h').read_text()
store=(stream/'ColumnRecord.h').read_text()
apis=[s.strip() for s in src.split('enum class ColumnRecordBirthCell')[1].split('{')[1].split('}')[0].split(',')[:-1]]
assert len(apis)==11 and apis[5]=='Visual'
assert set(re.findall(r'GetOrCreateFor\(\{[^,]+,ColumnRecordBirthCell::(\w+)',store))==set(apis)
assert 'if(untyped_nodes||!AdmissionBytesUpper())return std::nullopt;' in src
assert 'reserved_nodes<live_nodes||reserved_nodes-live_nodes>1' in src
assert 'stage == ColumnJobStage::Absent && !Find(column)' in store
insert=store[store.index('const auto key=PackColumnKey(input.column)'):]
steps=['return found->second','Birth.Declare','Birth.Advance','Records.try_emplace','Birth.ReleaseNode','Birth.untyped_nodes=previous_untyped']
assert [insert.index(s) for s in steps]==sorted(insert.index(s) for s in steps)
cases={x['id']:x['detail'] for x in route('birth')['cases'] if x['passed']}
controls={}
for i,api in enumerate(apis):
    a=cases['D2']['actual_api_rows'][i]
    f=cases['D3']['actual_api_refusals'][i]
    assert a['api']==f['api']==i and a['cold_requests']==1 and not a['hot_requests']
    assert a['before_input'] and a['before_declaration'] and f['before_allocation']
    assert f['old_data_retained'] and f['retry_bytes']==304*(1+f['actual_nodes'])==912 and f['after_erase_bytes']==608
    controls[api]=dict(cold_hot=a,refusal=f,kinds=[])
assert cases['D4']['frame_input_expired_replacement'] and cases['D4']['actual_exhaustion_no_wrap']
assert not cases['D4']['unbound_source_qualified']
# Each row describes a local contribution, not an additional summand on
# top of its enclosing callback. Separate callbacks can revisit the same key.
rows={}
def group(file,domain,entries):
    for kind,(api,limit) in entries.items():
        sites=v['bindings'][kind]
        assert len(sites)==1+(kind=='FlowTransfer') and all(s[0]==file for s in sites)
        assert kind not in rows
        assert re.search(r'case Kind::'+kind+r':\s*(?:case Kind::\w+:\s*)*return Cell::'+api+r';',src)
        controls[api]['kinds'].append(kind)
        rows[kind]=dict(sites=sites,api=api,domain=domain,local_input=limit)
group('World.cpp','ColumnWorldRecordDomain',{
    'WorldPending':('Raw','one pending note per XZ, also covered by WithDerived'),
    'WorldEmerge':('Emerge','one prepare per transition, allow three same-key calls including mirror and pending'),
    'WorldRenderReady':('Raw','one reset per ready transition'),
    'WorldSettledRepair':('Raw','one repair plus Meshing on same key'),
    'WorldFocusRepair':('Raw','one per visited slice, allow four calls including coverage')})
w=v['world_input']
assert w['keys']==3 and w['visits']==24*w['keys'] and w['calls']==4*w['visits']
group('MarkRelitInstall.cpp','ColumnRelitRecordDomain',{
    'PlanEntry':('Raw','one per applied primary plan'),
    'PlanStall':('Stall','one if stall flag set'),
    'PlanDarkRepair':('Raw','sum of both dirty lists, at most twice snapshot count for generated plans'),
    'PlanProgress':('Publish','one if dirty work scheduled'),
    'RelitSnapshot':('Raw','one per snapshot section'),
    'RelitTerminal':('Raw','one per primary XZ, bounded by both grounds and chunks')})
assert v['relit']['dirty']==2*v['relit']['snapshots'] and v['stale_install']['plans']==0
for s in v['sync_results']:
    assert s['before']==s['retained'] and s['after']<=s['nodes']==s['before']+s['keys']
    assert s['chunks']<=s['sections'] and s['bytes']==304*(s['nodes']+1)
group('ColumnFlowExecutor.cpp','ColumnFlowRecordDomain',{
    'FlowStage':('Stage','one per focus truth key and dispatch, also allow callback stage'),
    'FlowRetirement':('Stage','one lookup, zero births for Absent'),
    'FlowTruth':('Raw','one per interest column'),
    'FlowWorldIntent':('Intent','one external request, at most three calls with bound transfer'),
    'FlowTransfer':('Intent','one per enqueue plus two per probe, including restoration after partial failure'),
    'FlowEnqueue':('Intent','one promotion plus 64 replay keys times four kinds per drain, separate DerivedUpper per tick'),
    'FlowWork':('Raw','one per dispatch'),
    'FlowFocus':('Desired','one per derived focus on first mesh key')})
flow=route('flow')['cases']
assert len(flow)==19 and all(x['passed'] and x['observed_node_requests']==x['expected_cold_nodes'] for x in flow)
for t in v['domain']['rows']:
    n=max(0,t['requested'])
    probes=min(16,4*n)
    assert t['probes']==probes and t['calls']==2*(1+64*4+9+probes+min(probes,n))
assert v['pressure']['partial_only_transferred_kinds_cleared'] and v['pressure']['all4_transferred']
group('ChunkEmergeCoordinator.cpp','ColumnCoordinatorRecordDomain',{
    'CoordinatorSoftHeld':('Raw','one plus bound flow'),
    'CoordinatorLitCommitted':('Raw','one plus optional clear, ready transition and stage'),
    'CoordinatorCommittedClear':('ClearDebt','one per committed callback'),
    'CoordinatorFaceDebt':('FaceDebt','one per face notification'),
    'CoordinatorFaceMask':('FaceMask','one per nonzero mask'),
    'CoordinatorPublishProgress':('Publish','one per GPU progress callback'),
    'CoordinatorPublishFollowup':('Raw','one per GPU progress callback'),
    'CoordinatorFirstCoverage':('ClearDebt','one per first coverage'),
    'CoordinatorNeighborDebt':('FaceDebt','one per valid horizontal neighbor, at most four')})
assert [x['calls'] for x in v['coordinator']['rows']]==[0,0,6,4,6,1,0,1,0,2,5,0,0,0]
assert len(v['events'])==51 and [x['id'] for x in v['events'] if not x['domain']['installed']]==[4]
assert len(rows)==28 and set(rows)==set(v['bindings'])
assert [api for api,x in controls.items() if not x['kinds']]==['Visual']
p=v['phase']
assert p['after_birth']['bytes']==p['bytes']+304 and p['after_birth']['retained']==1
n=v['driver']['prefix']
for t in v['driver']['rounds']:
    assert t['before']==n and n<=t['after']<=n+t['keys']
    n=t['after']
assert v['cutoffs']==121
save(b/'verification.json',dict(references=refs,source_sha256=snap['sha256'],kinds=rows,apis=controls,
    direct_only=['Visual'],changing_retention=v['driver'],partial=v['pressure'],cutoffs=v['cutoffs']))
print(len(rows),len(controls),len(refs))
