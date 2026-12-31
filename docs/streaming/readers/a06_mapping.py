from pathlib import Path
import json,sys,hashlib,subprocess,os,time,shutil
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/a06-mapping-r1'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_A06_MAPPING_2026_12_12.json'
sys.path.insert(0,str(r/'tools'))
from engine_build_provenance import source_snapshot
spec=read(contract)
if not __debug__:raise RuntimeError('requires assertions')
def git(*args):return subprocess.check_output(['git',*args])
def blob(h,path):return git('show',h+':'+Path(path).resolve().relative_to(r).as_posix())
def checked(item):
 path=Path(item['path'])
 assert ref(path)==item,path
 return read(path)
source=source_snapshot(r)
assert read(b/'registration.json')==dict(contract=ref(contract),source=source)
p,w,e,q=[json.loads(blob(spec['head'],d/name)) for name in spec['files']]
a=p['steps'][5]
assert a['id']=='A06' and a['case_ids']==spec['original'] and a['acceptance']==spec['criteria']
assert a['attempt_log']==spec['receipts'] and len(spec['receipts'])==4
assert [x for x in q['rows'] if x['queue'] in ('Q03','Q04','Q05','Q06')]==spec['cases']
tests={'src/Test/'+name for name in ['DecorMeshIntegrationTest.cpp','JobAdmissionLifetimeTest.cpp','WorldOwnedStorageTest.cpp','TerrainSaveAdmissionSourceFixture.h']}
def changes(folder):
 old=read(folder/'registration.json')['source']['files']
 current=source['files']
 diff={k for k in set(old)|set(current) if old.get(k)!=current.get(k)}
 assert diff<=tests,diff
 return sorted(diff)
parents={}
results={}
for key,entry in zip(['q04_retry','q05_pool','cpu_join','q06_gpu'],spec['receipts']):
 assert a[key]==entry
 witness=Path(entry['required_postcommit_witness']['path'])
 h=read(witness)
 receipt=checked(entry['receipt'])
 proof=checked(h['verification'])
 assert h['clean'] and h['status']==entry['required_postcommit_witness']['status']
 assert receipt['verification']==h['verification'] and entry['receipt']==h['receipt']
 assert receipt['status']==proof['status']==entry['status'] and receipt['result']==proof['result']
 assert receipt['contract']==proof['contract']
 checked(receipt['contract'])
 assert ref(Path(receipt['reader']['path']))==receipt['reader']
 git('merge-base','--is-ancestor',h['head'],spec['head'])
 for f in h['tracked']:
  raw=blob(h['head'],f['path'])
  assert hashlib.sha256(raw).hexdigest()==f['sha256'] or hashlib.sha256(raw.replace(b'\n',b'\r\n')).hexdigest()==f['sha256'],f['path']
 replaced=[]
 for item in proof['references']+proof.get('retained',[])+proof.get('changed',[]):
  path=Path(item['path'])
  if ref(path)!=item:
   assert key in ('q04_retry','cpu_join') and path.name=='decor_mesh_integration_test.exe'
   replaced.append(item)
 parents[key]=dict(receipt=entry['receipt'],witness=ref(witness),head=h['head'],test_deltas=changes(witness.parent),superseded=replaced)
 results[key]=proof['result']
assert parents['q06_gpu']['witness']==spec['prior'] and not parents['q06_gpu']['test_deltas']
assert set(parents['q05_pool']['test_deltas'])<={'src/Test/DecorMeshIntegrationTest.cpp'}
gpu=results['q06_gpu']
assert gpu['cpu']==results['cpu_join']
subprocess.run([sys.executable,'-B',str(d/'readers/a06_q06_gpu.py')],check=True,timeout=90)
folder=Path(spec['prior']['path']).parent
decor=(folder/'decor.log').read_text(errors='replace')
gl=(folder/'gpu_material_visibility_driver_test.log').read_text(errors='replace')
assert 'gpu_slot_refusal retained=1' in gl
assert results['q04_retry']['coordinates']==1024 and 'mesh_retry_ack count=1024 replaced=1' in decor
for i in range(10):assert f'forgotten_mesh_case={i} retry_count=0' in decor
for k in ['remove','cancel']:assert decor.count('cache_'+k+'_successor drawable=1 current=1 publications=1 dirty=0 active=0 stale=0')==4
assert decor.count('outside_cpu_case ')==10 and all('terminal=1' in line for line in decor.splitlines() if 'outside_cpu_case ' in line)
for i,n in enumerate([1,2,3,0]):assert f'mesh_admission_owner mode={i} outcome={n} good=1' in decor
for i in range(3):assert f'cache_admission_debt mode={i} scheduled={int(i==2)} retained=1 successor=1' in decor
assert 'mesh_capacity_distinct_victim_retry PASS' in decor
pool=results['q05_pool']
assert pool['pool_pending']==256 and pool['shared_work']==8 and pool['limits_MiB']==[96,128,256]
assert [row['pending'] for row in pool['io']]==[[513,0,1],[256,257,1]]
assert pool['cooperative']['physical_limit']==8 and len(pool['legacy_sites'])==13
native=b.parent/'j31-native-r1'
assert set(changes(native))==tests
nw=read(native/'postcommit-witness.json')
git('merge-base','--is-ancestor',nw['head'],spec['head'])
nv=checked(nw['verification'])
for item in nv['references']:assert ref(Path(item['path']))==item
lease=read(native/'lease/terrain-save-probe/report.json')
assert lease['status']=='PASS' and lease['mesh_completed_overflow']['actual_successor_published']
assert lease['mesh_completed_cancel']['actual_successor_published'] and lease['mesh_protected_cancel']['protected_published_without_reschedule']
project=r/'build/desktop-msvc/CubatariumObjects_render_mesh.vcxproj'
assert 'MeshCaptureWorker.cpp' in project.read_text(encoding='utf-8-sig') and 'CUBATARIUM_CAPTURE_WORKER_FIXTURE' not in project.read_text(encoding='utf-8-sig')
assert '#else\n  static constexpr bool kWorkerCaptureEnabled = false;' in (r/'src/Render/Mesh/MeshCaptureWorker.h').read_text()
routes={'Q03-C1':'capture_store_lifetime 0..3 + allocation refusals','Q03-N1':'production worker disabled; opt-in direct handoff only','Q04-R1':'J31 actual overflow successor + retry pressure','Q04-R2':'J31 completed cancel and cache_cancel_successor','Q04-R3':'selective_mesh_lease_worker_case + protected cancel','Q04-R4':'same-key supersession + mixed saturation','Q04-C1':'live resize, distinct victim, stale acknowledgement','Q04-C2':'forgotten_mesh_case, cache_remove/cancel_successor, outside_cpu_case','Q04-C3':'mesh_admission_owner, cache_admission_debt and result cap','Q05-C1':'pool producer limits plus current CPU resize and cancellation','Q06-R1':'section ownership reuse with current GL lifecycle and publication','Q06-C1':'quota, staging denial, byte boundary and recovery','Q06-C2':'21 cancellation and 9 mixed successor cases, 9 replacement boundaries'}
mapping=[]
for row in spec['cases']:
 key=row['id']
 artifacts=[]
 for x in [row]+row.get('subcases',[]):
  path=r/x['evidence']
  if key!='Q03-N1':assert read(path)['status'].startswith(('SCOPED_PASS','COMPLETE'))
  artifacts.append(dict(id=x['id'],original=ref(path)))
 mapping.append(dict(id=key,route=routes[key],records=artifacts,verdict='INAPPLICABLE' if key=='Q03-N1' else 'PASS'))
assert {x['id'] for x in mapping}==set(routes) and sum(len(x['records']) for x in mapping)==23
v=dict(status='PASS_A06_MAPPING_REQUIRES_COMMITTED_WITNESS',contract=ref(contract),parents=parents,native=ref(native/'postcommit-witness.json'),project=ref(project),mapping=mapping,criteria=spec['criteria'],result=dict(capture=512,completed=[6,11,2,13],retry=1024,pool=pool['pool_pending'],limits=pool['limits_MiB'],work=8,packed=gpu['sizes'][1],upper_credit_only=gpu['credit_only_packet_bound']))
out=b/'verification.json'
if out.exists():assert read(out)==v
else:save(out,v)
print(v['status'],len(mapping))
