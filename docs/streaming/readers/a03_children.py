from pathlib import Path
import json,sys,hashlib,subprocess,os,time,shutil
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/a03-children-r2'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_A03_CHILDREN_R2_2026_12_13.json'
sys.path.insert(0,str(r/'tools'))
from engine_build_provenance import source_snapshot
spec=read(contract)
if not __debug__:raise RuntimeError('requires assertions')
reg=dict(contract=ref(contract),source=source_snapshot(r))
assert read(b/'registration.json')==reg
prior=Path(spec['prior']['path'])
assert ref(prior)==spec['prior'] and read(prior)['head']==spec['head']
assert read(prior)['status']=='PASS_COMMITTED_A03_QUEUED'
refs=[ref(b/'registration.json')]
failed=Path(spec['previous']['path'])
assert ref(failed)==spec['previous'] and read(failed)['status']=='FAIL_FIXTURE_MISSING_BIOMES'
for record in read(failed)['records']: assert ref(Path(record['path']))==record
refs.append(ref(failed))
times={}
reports={}
for name,cmd in spec['commands'].items():
 outcome=b/(name+'.outcome.json')
 q=read(outcome)
 assert q['command']==cmd and q['source']==reg['source'] and q['exit_code']==0 and 0<q['seconds']<=spec['timeout_seconds'].get(name,240)
 times[name]=q['seconds']
 refs.extend([ref(outcome),ref(b/(name+'.log'))])
 if name=='build':continue
 path=b/(name+'.json')
 refs.append(ref(path))
 j=read(path)
 if name in ('history','repeat2'):
  assert j['status']=='PASS_SCOPED_RT2_NINE_SELECTED_INPUTS' and not j['failures'] and not j['whole_domain_qualified']
  assert [i['id'] for i in j['cases'] if i['pass']]==['R23','R24','R25']
  assert len(j['missing_rows'])==18 and len(j['missing_families'])==9 and all(j['negative_binding'].values())
  h=j['live_history']
  assert h['status']=='PASS' and h['families']==511 and h['aliases']==2
  assert h['escaped']==h['callbacks']==1 and h['construction']==2
  assert h['live_text']>h['retired_text']>0 and h['image_decoder']>0 and h['managed_payload']>0
  assert not h['owner_rows'] and not h['whole_history']
  assert h['pinned'] and h['retired'] and h['overflow_refused']
  assert h['observer_bytes']==8 and h['scope_bytes']>0 and h['entry_bytes']>0
  z=j['worldgen_history']
  assert z['child_bytes']>0 and z['two_children']==2*z['child_bytes']
  assert z['weak_reserve']>0 and z['observer_bytes']==16 and z['inline_bytes']>0
  assert z['capacity']==8 and z['independent_retirement'] and z['overflow_refused']
  assert z['child_overflow'] and not z['retired_bytes']
  reports[name]=dict(h,diagnostics=z)
 elif name in ('queued1','queued2'):
  assert j['status']=='PASS' and not j['whole'] and j['cancel_retired']
  assert j['packs']==2 and j['features']==j['refs']==3 and j['completed']==4
  assert j['pair']>max(j['initial_pair'],j['second_pair'])
  assert j['pair']==j['expected']>j['after_pair'] and j['pack']>j['after_pack']
  reports[name]=j
 elif name=='cooperative':
  assert j['status']=='PASS' and j['queued_requests']==j['completed_results']==8
  assert not j['completed_catalog_payloads'] and not j['cancelled_payloads']
  reports[name]=j
 elif name=='pack':
  assert j['status']=='PASS_SCOPED_PACK_REGISTRY_INPUT_SOURCE' and not j['failures']
  reports[name]=j['status']
 else:
  assert j['status']=='PASS' and not j['failed_cases']
  reports[name]=j['status']
assert reports['history']==reports['repeat2'] and reports['queued1']==reports['queued2']
result=dict(queue_exe=ref(r/spec['commands']['queued1'][0]),times=times,reports=reports,unit_exe=ref(r/spec['commands']['history'][0]),source=reg['source']['sha256'])
v=dict(status='PASS_A03_CHILDREN',result=result,refs=refs)
out=b/'verification.json'
if out.exists():assert read(out)==v
else:save(out,v)
print(v['status'],times)