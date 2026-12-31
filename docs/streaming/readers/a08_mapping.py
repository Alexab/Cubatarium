from pathlib import Path
import json,sys,hashlib,subprocess,os,time,shutil
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/a08-mapping-r1'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_A08_MAPPING_2026_12_13.json'
sys.path.insert(0,str(r/'tools'))
from engine_build_provenance import source_snapshot
spec=read(contract)
if not __debug__:raise RuntimeError('requires assertions')
def git(*args):return subprocess.check_output(['git',*args])
def blob(h,path):return git('show',h+':'+Path(path).relative_to(r).as_posix())
def check(f):
 path=Path(f['path'])
 assert ref(path)==f,path
 return read(path)
source=source_snapshot(r)
assert read(b/'registration.json')==dict(contract=ref(contract),source=source)
p,w,e,q=[json.loads(blob(spec['head'],d/name)) for name in spec['files']]
a=p['steps'][7]
assert a['id']=='A08' and a['case_ids']==spec['original'] and a['acceptance']==spec['criteria']
assert a['attempt_log']==spec['receipts'] and len(spec['receipts'])==8
assert [x for x in q['rows'] if x['queue'] in ('Q09','Q11','Q12')]==spec['cases']
assert [x for x in next(row for row in q['rows'] if row['id']=='LIMIT-C1')['subcases'] if x['id'] in a['case_ids']]==spec['limits']
parents={}
results={}
names='q09_generation q11_seal q12_face native_release joint_pressure queue_storage queue_ingress queue_profile'.split()
for key,entry in [('A07',p['steps'][6])]+list(zip(names,spec['receipts'])):
 witness=Path(entry['required_postcommit_witness']['path'])
 h=read(witness)
 receipt=check(h['receipt'])
 proof=check(h['verification'])
 assert h['clean'] and h['status']==entry['required_postcommit_witness']['status']
 assert receipt['verification']==h['verification'] and receipt['result']==proof['result']
 assert receipt['status']==proof['status']
 contract_doc=check(receipt['contract'])
 assert ref(Path(receipt['reader']['path']))==receipt['reader']
 git('merge-base','--is-ancestor',h['head'],spec['head'])
 for f in h['tracked']:
  path=Path(f['path'])
  raw=blob(h['head'],path)
  if f['sha256'] not in [hashlib.sha256(buf).hexdigest() for buf in [raw,raw.replace(b'\n',b'\r\n')]]:
   assert ref(path)==f and raw==path.read_bytes().replace(b'\r\n',b'\n'),path
 if key!='A07':
  assert a[key]==entry and entry['receipt']==h['receipt'] and entry['status']==receipt['status']
  assert git('rev-parse',h['head']+'^').decode().strip()==last
  assert contract_doc['head']==last and contract_doc['prior']==parents[prev]['witness']
  for f in proof['refs']:assert ref(Path(f['path']))==f,f['path']
  if 'previous' in contract_doc:
   old=contract_doc['previous']
   check(old['contract'])
   for f in old.get('artifacts',old.get('files',[])):assert ref(Path(f['path']))==f
  for name,cmd in contract_doc['commands'].items():
   outcome=read(witness.parent/(name+'.outcome.json'))
   assert outcome['command']==cmd and 0<outcome['seconds']<=contract_doc['timeout_seconds'][name]
   assert outcome['exit_code']==(2 if name=='lease' else 0)
 else:
  assert entry['status']=='COMPLETE' and entry['closure_receipt']==h['receipt']
 parents[key]=dict(receipt=h['receipt'],witness=ref(witness),head=h['head'])
 results[key]=proof['result']
 last=h['head']
 prev=key
assert last==spec['head'] and parents[prev]['witness']==spec['prior']
assert read(witness.parent/'registration.json')['source']==source
subprocess.run([sys.executable,'-B',str(d/'readers/a08_profile.py')],check=True,timeout=60)
mapping=[]
for row in spec['cases']:
 assert row['status']=='REUSE'
 records=[]
 for item in row.get('subcases',[row]):
  f=r/item['evidence']
  z=read(f)
  assert item['status']=='REUSE' and (z['status'] in ['PASS','COMPLETE'] or
      z['status'].startswith('SCOPED_PASS_') and z['ledger_subcase'].startswith(item['id']))
  records.append(dict(id=item['id'],original=ref(f),scoped_status=z['status']))
 mapping.append(dict(id=row['id'],records=records,verdict='PASS'))
assert [len(x['records']) for x in mapping]==[1,4,4,1,3]
g=results['q09_generation']
sched=g['scheduler']
assert sched['requested']['owners']['active']==sched['requested']['owners']['queued']==1024
stock=sched['stock']['full']
assert stock['owners']['ready']==stock['owners']['retained']==stock['owners']['result_capacity']==8
assert stock['owners']['state_capacity']==2048 and stock['pool_workers']==4
assert stock['ready_bytes']<=stock['live']<=stock['reserved']<=stock['buffer_limit']==134217728
assert g['extent']['contained'] and g['extent']['columns']>1 and g['extent']['source']['declared']
assert g['progress']['exact_same_capacity_retry'] and g['progress']['owners_retired'] and g['retirement_cycles']==8
assert sched['released']['owners']['active']==sched['released']['live']==0
assert results['q11_seal']['refusals']==23 and results['q12_face']['refusals']==8
for key in ('native_release','joint_pressure'):
 x=results[key]
 assert x['smoke']=='UNTESTED' and set(x['untested'])=={'route','inspection','visual','fixture_opaque_depth','performance'}
 assert x['face_successors']==3 and x['pressure']['held_while_full'] and x['pressure']['seed_retired']
 assert x['pressure']['receivers']==x['pressure']['reached'] and not x['expected_fixed_order_control']
assert x['executable']==ref(r/'bin/Cubatarium.exe')
joint=x['joint']
assert joint['active']==joint['queued_after']==1024 and all(joint[k] for k in 'refused paused installed readmitted resumed retired'.split())
assert results['queue_storage']['repeat_identical'] and len(results['queue_storage']['rows'])==15
assert results['queue_ingress']['ingress']==results['queue_profile']['ingress']
profile=results['queue_profile']['profile']
assert profile['accepted']==41 and profile['refused_then_resumed']==33 and profile['small']==profile['retired']==8
for case,keys in zip(spec['limits'],[names[:1]+['joint_pressure'],names[1:]]):
 mapping.append(dict(id=case['id'],requirement=case['required_result'],sources=keys,verdict='PASS'))
assert [x['id'] for x in mapping[-2:]]==spec['original']
result=dict(requests=1024,ready=8,pool_workers=4,buffer_limit=stock['buffer_limit'],physical_extent=g['extent'],
 joint=joint,profile=profile,storage_profiles=15,ingress=results['queue_ingress']['ingress'],native_untested=x['untested'])
v=dict(status='PASS_A08_MAPPING_REQUIRES_COMMITTED_WITNESS',result=result,parents=parents,mapping=mapping)
out=b/'verification.json'
if out.exists():assert read(out)==v
else:save(out,v)
print(v['status'],len(mapping))
