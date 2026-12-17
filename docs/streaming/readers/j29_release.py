from pathlib import Path
import json,sys,hashlib,subprocess,os,time,shutil
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/j29-release-r1'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_J29_RELEASE_2026_12_12.json'
import re
if not __debug__:raise RuntimeError('requires assertions')
sys.path.insert(0,str(r/'tools'))
from engine_build_provenance import source_snapshot
spec=read(contract)
reg=read(b/'registration.json')
assert reg==read(b/'end.json')==dict(contract=ref(contract),source=source_snapshot(r))
prior=Path(spec['prior']['path'])
assert ref(prior)==spec['prior'] and read(prior)['head']==spec['head']
assert read(prior)['status']=='PASS_COMMITTED_J28_LIFECYCLE'
assert read(prior)['verification']==ref(prior.parent/'verification.json')
refs=[ref(b/x) for x in ('registration.json','end.json','targets.json')]
targets=read(b/'targets.json')
assert len(targets)==22 and set(targets)==set(spec['targets'])
for name,item in targets.items():
 assert item==ref(r/'build/desktop-msvc/Release'/(name+'.exe'))
def check(name,cmd,kind,force=None):
 p=b/(name+'.outcome.json')
 q=read(p)
 assert q['command']==cmd and q['exit_code']==0 and q['force']==force,name
 assert 0<q['seconds']<=spec['timeout_seconds'][kind]
 log=b/(name+'.log')
 refs.extend([ref(p),ref(log)])
 return log.read_text(errors='replace')
check('build',spec['commands'][0],'build')
s=check('ctest',spec['commands'][1],'ctest')
assert len(spec['tests'])==25 and '100% tests passed, 0 tests failed out of 25' in s
assert sorted(re.findall(r'Test\s+#\d+: (\w+)\s+\.+\s+Passed',s))==sorted(spec['tests'])
assert 'pressure_publish completed=257 builds=257 dirty=0 settled=1' in s
for a in range(2):
 for c in range(2):assert f'cpu_replacement column={a} completed={c} current=1' in s
for phase in range(3):
 for mode in range(3):
  assert f'replacement_boundary mode={mode} phase={phase} retired=1 neighbor=1' in s
  assert f'replacement_publish mode={mode} phase={phase} current=1 settled=1' in s
 for mode in range(7):
  assert f'gpu_pending_cancel mode={mode} phase={phase} boundary=1 current=1' in s
assert len(re.findall(r'packed_settings_handoff phase=[0-5] refusal_cutoffs=[1-9]\d*',s))==6
routes=spec['routes']
assert len(routes)==77
markers=dict(policy='edit_mesh_remesh_policy_test: ok',seam='DigSeamQueueTest OK',
 U07='column_flow_scheduler_test: OK',U08='column_emerge_bump_test: OK',
 U09='column_desired_stage_test: OK',U10='column_job_graph_stage_test: PASS',
 U11='chunk_render_demand_test OK',U12='pending_light_coverage_test: OK',
 U13='demanded_air_lifetime_test: OK',U14='light_calculation_certificate_test: OK')
logs={}
data={}
binary={}
for name,v in routes.items():
 path=Path(v['args'][0])
 if path.stem not in binary:
  binary[path.stem]=ref(path)
  assert binary[path.stem]['sha256']==targets[path.stem]['sha256']
 logs[name]=check(name,v['args'],'route',v['force'])
 if not v['prior']:
  assert name=='world' or markers[name] in logs[name],name
  continue
 p=Path(v['prior']['path'])
 assert ref(p)==v['prior']
 old=read(p)
 after=b/(name+'.json')
 refs.append(ref(after))
 actual=read(after)
 data[name]=actual
 if 'physical_seconds' in old:
  assert 0<actual['physical_seconds']<=10
  old['physical_seconds']=actual['physical_seconds']
 if name=='U06':
  probe=b/'proxy'
  outcome=read(probe/'outcome.json')
  assert outcome['command']==read(probe/'gate.json')['command'] and outcome['exit_code']==0
  assert outcome['source']==ref(probe/'proxy.cpp') and outcome['log']==ref(probe/'proxy.log')
  assert (probe/'proxy.log').read_bytes().endswith(b'old=1,16 new=0,0 reused=1,3072 size=40')
  refs.extend(ref(probe/x) for x in ('gate.json','outcome.json','proxy.cpp','proxy.log'))
  item=old['ordinary_cases'][0]
  assert item['construction_attempts']==item['refusal_prefixes']==266 and item['whole_fixture_peak']==108542
  item['construction_attempts']-=1
  item['refusal_prefixes']-=1
  item['whole_fixture_peak']-=16
 if name in ('cpu','cpu0'):
  assert 0<actual['before']['worker_ticks']<=old['before']['worker_ticks']
  old['before']['worker_ticks']=actual['before']['worker_ticks']
 if name=='gpu7':
  assert actual['recovery_foreign_requests']==0 and 0<actual['recovery_rounds']<=old['recovery_rounds']<=8
  old.update(recovery_rounds=actual['recovery_rounds'],recovery_foreign_requests=0)
 if name=='gpu':
  steps=actual['consumer']['ticks']
  assert 0<steps<=old['consumer']['ticks']
  rows=old['dirty_delivery']
  assert len(rows)==old['consumer']['ticks']+3 and all(x==rows[1] for x in rows[1:-2])
  old['dirty_delivery']=[rows[0]]+[rows[1]]*steps+rows[-2:]
  old['consumer']['ticks']=steps
 assert actual==old,name
assert 'world_mesh_service_test: OK' in logs['world']
layout=data['U01']['layout_before_gate']
assert layout['node']==layout['sentinel']==304 and layout['iterator_debug_level']==0
world=data['U05']
root=data['U06']
assert world['status']==root['status']=='PASS'
assert world['parent_inline']==[layout['world_expected'],1616,64]
assert world['ordinary_equality_checks']==48 and world['ordinary_refusal_prefixes']==352
assert root['objects']==layout['root_objects'] and root['coallocated']==layout['root_coallocated']
assert root['objects'][0]==20072 and root['coallocated'][0]==20088
assert all(x['weak_reserved_exact'] and x['query_allocate0'] and x['refusal_prefixes']==x['construction_attempts'] for x in root['ordinary_cases'])
scheduler={k:int(v) for k,v in re.findall(r'(\w+)=(\d+)',logs['U07'])}
assert scheduler==read(b.parent/'r22-cooldown-r1/verification.json')['summary']['layout']
assert scheduler['world_record_node_bytes']==scheduler['world_record_empty_allocator_bytes']==304
assert scheduler['scheduler_peak_allocator_bytes']==scheduler['scheduler_full_allocator_bytes']==147584
q=data['record-union']
assert sum(q['live_domain']['parts'])==q['live_domain']['total']
assert q['map_requests']['total']==304*(q['live_domain']['total']+1)
assert q['map_requests']['layout_rejected']
cuts=[v for n,v in data.items() if n.startswith('record-cut-')]
assert len(cuts)==13 and all(x['passed'] and x['data_preserved'] and x['same_input_retry_complete'] and x['refusal']['accepted_owner_and_data_preserved'] for x in cuts)
assert data['backing']['layout']==[40,40] and data['backing']['projection'][6]==data['backing']['projection'][7]
assert data['owner']['cells']==12
status='PASS_J29_RELEASE'
v=dict(status=status,source=reg['source']['sha256'],contract=ref(contract),references=refs,binary=binary,
 result=dict(targets=len(targets),tests=len(spec['tests']),routes=len(routes),reports=len(data),layout=layout,scheduler=scheduler,record_bytes=q['map_requests']['total'],record_cuts=len(cuts),world_refusals=world['ordinary_refusal_prefixes'],ring=data['backing']['layout']))
out=b/'verification.json'
if out.exists(): assert read(out)==v
else:save(out,v)
print(status,v['result'])
