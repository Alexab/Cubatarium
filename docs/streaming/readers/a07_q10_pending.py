from pathlib import Path
import json,sys,hashlib,subprocess,os,time,shutil
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/a07-q10-pending-r2'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_A07_Q10_PENDING_R2_2026_12_13.json'
sys.path.insert(0,str(r/'tools'))
from engine_build_provenance import source_snapshot
spec=read(contract)
paths=["src/Test/TerrainReadAdmissionSourceFixture.h","src/Test/TerrainSaveAdmissionSourceFixture.h","src/Test/ColumnMetadataUnionFixture.h","src/World/IO/ColumnSaveReceipt.h","src/World/IO/TerrainSliceLoad.h","src/Test/OrdinaryNewObservation.h"]
def fixtures():return [ref(r/k) for k in paths]
reg=dict(contract=ref(contract),source=source_snapshot(r),fixtures=fixtures())
assert reg==read(b/'registration.json')
prior=Path(spec['prior']['path'])
assert ref(prior)==spec['prior'] and read(prior)['head']==spec['head']
assert read(prior)['status']=='PASS_COMMITTED_A07_Q10_DELIVERY'
refs=[ref(b/'registration.json'),ref(r/'build/desktop-msvc/Release/world_owned_storage_test.exe')]
assert list(spec['commands'])==['build','read','save','union','read2','save2','union2']
for name,cmd in spec['commands'].items():
 outcome=b/(name+'.outcome.json')
 q=read(outcome)
 assert q['command']==cmd and q['exit_code']==0 and 0<q['seconds']<=spec['timeout_seconds'][name]
 refs.extend([ref(outcome),ref(b/(name+'.log'))])
 if name!='build':
  assert cmd[-1]==str(b/(name+'.json'))
  refs.append(ref(Path(cmd[-1])))
if not __debug__:raise RuntimeError('requires assertions')
for f in [spec['previous']['contract'],*spec['previous']['files']]:assert ref(Path(f['path']))==f
def verify(suffix):
 a=read(b/('read'+suffix+'.json'))
 s=read(b/('save'+suffix+'.json'))
 u=read(b/('union'+suffix+'.json'))
 assert a['status']=='PASS_SCOPED_N11_II_I04_READ_ADMISSION'
 assert s['status']=='PASS_SCOPED_N11_II_I05_SAVE_ADMISSION'
 assert u['status']=='PASS_K03_METADATA6_MARKER4_CURRENT_OWNER_PHASE_UNION'
 assert len(u['cases'])==6 and all(c['passed'] for c in u['cases'])
 assert a['production_created_cooldowns']==256 and a['world_retirement_rejected'] and a['original_data_retained']
 assert s['stale_and_duplicate_ack_controls'] and s['ram_overlap_preserved']
 def check_read(row,n,m):
  h=row['backing']
  assert row['plans']==h['owners']==n and row['cooldowns']==m
  assert n<=row['plan_limit']==32 and n+m<=row['owner_limit']==256
  assert not h['attempts'] and h['exclusive']==sum(h[k] for k in ['plans','delays','slices','air'])
  assert h['plans'] and h['delays'] and bool(h['shared_cancellation'])==bool(n)
  assert h['shared_cancellation']==n*24
 def check_save(row,n,m):
  h=row['backing']
  assert row['batches']==row['markers']==n and row['receipts']==m
  assert not h['attempts'] and h['exclusive']==sum(h[k] for k in ['batches','markers','receipts','pending','stamps','folders'])
  assert h['batches'] and h['markers'] and h['receipts']
  assert bool(h['pending'])==bool(n) and bool(h['stamps'])==bool(m)==bool(h['folders'])
 for key,n,m in [('pressure',32,0),('cancelled',0,0),('mixed',32,224),('combined_full',0,256),('after_expiry',0,0),('original_retry',1,0)]:
  check_read(a[key],n,m)
 check_save(s['pressure'],128,128)
 check_save(s['ready'],128,128)
 assert s['pressure']['backing']==s['ready']['backing'] and s['ready']['ready_acks']==256
 check_save(s['pressure']['second_wave'],128,256)
 check_save(s['consumed'],0,256)
 check_save(s['failure'],0,1)
 check_save(s['retried'],0,1)
 check_read(u['pending_io']['read'],1,0)
 check_save(u['pending_io']['save'],1,1)
 assert u['storage_overlap']==dict(upper=24431,lanes=[1,1,1,1,96,1])
 edit=u['revision']
 assert 0<edit['older']!=edit['current'] and edit['dirty_after_old'] and not edit['dirty_after_current']
 check_save(edit['ready'],1,1)
 check_save(edit['terminal'],0,0)
 assert edit['ready']['ready_acks']==2 and not edit['terminal']['physical_writes']

 assert a['mixed']['backing']['plans']==(32+1)*400+64*16
 assert a['mixed']['backing']['delays']==225*40+512*16+39
 assert a['combined_full']['backing']['delays']==257*40+512*16+39
 assert a['mixed']['backing']['slices']==32*160
 assert s['pressure']['backing']['batches']==129*160+512*16+39
 assert s['pressure']['backing']['markers']==129*32+512*16+39
 assert s['consumed']['backing']['receipts']==257*176+512*16+39
 assert a['cancelled']['physical_loads']==0 and a['mixed']['physical_loads']==32
 assert s['pressure']['second_wave']['physical_writes']==256
 assert s['pressure']['second_wave']['backing']['stamps']==256*56
 assert u['pending_io']['read']['physical_loads']==1 and u['pending_io']['save']['physical_writes']==2
 result=dict(read={k:a[k] for k in ['pressure','mixed','combined_full','after_expiry','cancelled','original_retry']},
   save={k:s[k] for k in ['pressure','ready','consumed','failure','retried']},
   concurrent=u['pending_io'],relight=u['storage_overlap'],revision=edit)
 return result
first,second=verify(''),verify('2')
assert first['revision']['older']==second['revision']['older'] and first['revision']['current']==second['revision']['current']
v=dict(status='PASS_A07_Q10_PENDING',result=first,repeat=second,previous=spec['previous'],refs=refs)
out=b/'verification.json'
if out.exists():assert read(out)==v
else:save(out,v)
print(v['status'])
