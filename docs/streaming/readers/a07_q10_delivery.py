from pathlib import Path
import json,sys,hashlib,subprocess,os,time,shutil
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/a07-q10-delivery-r2'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_A07_Q10_DELIVERY_R2_2026_12_13.json'
sys.path.insert(0,str(r/'tools'))
from engine_build_provenance import source_snapshot
spec=read(contract)
paths=["src/App/Platform/AsyncIoStorageFixture.cpp","src/Test/AsyncIoStorageTest.cpp","src/Test/AsyncIoStorageFixture.h"]
def fixtures():return [ref(r/k) for k in paths]
reg=dict(contract=ref(contract),source=source_snapshot(r),fixtures=fixtures())
assert reg==read(b/'registration.json')
prior=Path(spec['prior']['path'])
assert ref(prior)==spec['prior'] and read(prior)['head']==spec['head']
assert read(prior)['status']=='PASS_COMMITTED_A07_Q08_ASYNC'
refs=[ref(b/'registration.json'),ref(r/'build/desktop-msvc/Release/async_io_storage_test.exe')]
assert list(spec['commands'])==['build','delivery','admission']
for name,cmd in spec['commands'].items():
 outcome=b/(name+'.outcome.json')
 q=read(outcome)
 assert q['command']==cmd and q['exit_code']==0 and 0<q['seconds']<=spec['timeout_seconds'][name]
 refs.extend([ref(outcome),ref(b/(name+'.log'))])
 if name!='build':
  assert cmd[-1]==str(b/(name+'.json'))
  refs.append(ref(Path(cmd[-1])))
a=read(b/'admission.json')
assert a['status']=='PASS_SCOPED_N11_I_ACTUAL_IO_CREDIT_SOURCE'
assert a['source_limits']==[256,256,1,1] and a['source_total_limit']==514
assert a['query_count']==8 and not a['query_requests'] and all(a['boundary_checks'])
x=read(b/'delivery.json')
assert x['status']=='PASS_Q10_DELIVERY_OVERLAP'
for mode in ['normal','shared']:
 z=x[mode]
 n=z['read_workers']
 assert n>0 and z['participants']==n+2 and z['write_workers']==z['flag_workers']==1
 assert z['admitted_slots']==[n,4,1,0] and z['repeated_delivery_refused']
 assert z['joined_requested_bytes']==sum(z[k] for k in ['joined_local_bytes','shared_backing_bytes','queued_or_active_callable_bytes','queued_or_active_capture_bytes','pool_slots_bytes','completion_slots_bytes','returned_slots','returned_backing','disk_index_bytes'])
 assert z['joined_local_bytes']>=z['codec_input_bytes']+z['codec_output_bytes']+z['codec_scratch_bytes']
 assert z['codec_stack_bytes']>0
 h=z['delivery']
 for key,credits,held in [('held',[n,4,1],[n,4,1]),('overlap',[n+1,5,1],[n,4,1]),('partial',[n+1,5,1],[n+1,3,1]),('successor',[1,1,0],[1,1,0]),('resumed',[1,1,1],[1,1,1]),('retired',[0]*3,[0]*3)]:
  y=h[key]
  assert y['credits']==credits+[0] and y['held']==held
  assert y['ready']==([1,1,0] if key=='overlap' else [0]*3)
  assert y['total']==y['backing']+y['index'] and min(y['index'],y['returned_slots'])>0
 assert h['retired']['returned_payload']==0 and h['retired']['returned_slots']==h['resumed']['returned_slots']
 assert [h[k]['credit_aliases'] for k in ['held','overlap','partial','successor','resumed','retired']]==[3,3,1,0,0,0]
assert x['normal']['dedicated_writer'] and not x['shared']['dedicated_writer']
assert x['normal']['read_workers']==x['shared']['read_workers']+1
assert x['queued']['queued']==x['worker_stages']['entered']==[2,1,2,1,1,2]
assert x['completed']['completed']==[2,5,1] and x['drained']['completed']==[0,0,0]
j=x['joined']
assert j['io_requested']+j['registry_upper']==j['combined_upper']
assert j['registry_references'] and j['foreign_root_controls'] and j['missing_and_foreign_delivery_rejected']
assert x['registry']['retired'] and x['index']['warmed']>x['index']['cold']
assert x['index_commit']['physical_recovery'] and x['index_commit']['grow_existing_refusals']>0
c=x['cancel']
assert c['cancelled_before_publish'] and c['receipt_restore_handoff'] and c['receipt_checksum_scratch']>0
for k in ['loads','writes','warmup']:
 assert a[k]['status']=='PASS' and a[k]['source_retired']['admitted']==[0]*4
assert a['loads']['limit']==a['writes']['limit']==256
assert a['writes']['physical_byte_match'] and a['warmup']['cancelled_retry']
assert a['flag_returned']['admitted']==[0,0,1,0] and a['flag_retired']['admitted']==[0]*4
for f in [spec['previous']['contract'],*spec['previous']['files']]:assert ref(Path(f['path']))==f
v=dict(status='PASS_A07_Q10_DELIVERY',result=dict(delivery=x,limits=a['source_limits'],previous=spec['previous']),refs=refs)
out=b/'verification.json'
if out.exists():assert read(out)==v
else:save(out,v)
print(v['status'])
