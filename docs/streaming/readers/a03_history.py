from pathlib import Path
import json,sys,hashlib,subprocess,os,time,shutil
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/a03-history-r1'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_A03_HISTORY_2026_12_13.json'
sys.path.insert(0,str(r/'tools'))
from engine_build_provenance import source_snapshot
spec=read(contract)
if not __debug__:raise RuntimeError('requires assertions')
reg=dict(contract=ref(contract),source=source_snapshot(r))
assert read(b/'registration.json')==reg
prior=Path(spec['prior']['path'])
assert ref(prior)==spec['prior'] and read(prior)['head']==spec['head']
assert read(prior)['status']=='PASS_COMMITTED_A03_SAVES'
refs=[ref(b/'registration.json')]
times={}
reports={}
control=read(b/'path-control.json')
assert control['parent']==ref(contract) and control['prior']==[ref(b/(n+'.json')) for n in ('history','repeat')]
assert control['command']==spec['commands']['history'][:-1]+[str(b/'recheck.json')] and control['timeout_seconds']==240
refs.append(ref(b/'path-control.json'))
for name,cmd in dict(spec['commands'],recheck=control['command']).items():
 outcome=b/(name+'.outcome.json')
 q=read(outcome)
 assert q['command']==cmd and q['source']==reg['source'] and q['exit_code']==0 and 0<q['seconds']<=spec['timeout_seconds'].get(name,240)
 times[name]=q['seconds']
 refs.extend([ref(outcome),ref(b/(name+'.log'))])
 if name=='build':continue
 path=b/(name+'.json')
 refs.append(ref(path))
 j=read(path)
 if name in ('history','repeat','recheck'):
  assert j['status']=='PASS_SCOPED_RT2_NINE_SELECTED_INPUTS' and not j['failures'] and not j['whole_domain_qualified']
  assert [i['id'] for i in j['cases'] if i['pass']]==['R23','R24','R25']
  assert len(j['missing_rows'])==18 and len(j['missing_families'])==9 and all(j['negative_binding'].values())
  h=j['live_history']
  assert h['status']=='PASS' and h['families']==511 and h['aliases']==2
  assert h['escaped']==h['callbacks']==1 and h['construction']==2
  assert h['live_text']>h['retired_text']>0 and h['image_decoder']>0 and h['managed_payload']>0
  assert not h['owner_rows'] and not h['whole_history']
  reports[name]=h
 else:
  assert j['status']=='PASS' and not j['failed_cases']
  reports[name]=j['status']
assert reports['history']==reports['recheck']
assert all(reports['repeat'][k]==v for k,v in reports['history'].items() if k!='managed_payload')
assert reports['history']['managed_payload']-reports['repeat']['managed_payload']==16
result=dict(times=times,reports=reports,unit_exe=ref(r/spec['commands']['history'][0]),source=reg['source']['sha256'])
v=dict(status='PASS_A03_HISTORY',result=result,refs=refs)
out=b/'verification.json'
if out.exists():assert read(out)==v
else:save(out,v)
print(v['status'],times)