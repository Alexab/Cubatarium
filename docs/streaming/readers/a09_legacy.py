from pathlib import Path
import json,sys,hashlib,subprocess,os,time,shutil
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/a09-legacy-r1'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_A09_LEGACY_2026_12_13.json'
sys.path.insert(0,str(r/'tools'))
from engine_build_provenance import source_snapshot
spec=read(contract)

from copy import deepcopy
if not __debug__:raise RuntimeError('Assertions required')
reg=read(b/'registration.json')
assert reg['contract']==ref(contract) and reg['source']==source_snapshot(r)
prior=Path(spec['prior']['path'])
assert ref(prior)==spec['prior'] and read(prior)['head']==spec['head']
assert read(prior)['status']=='COMMITTED_INCOMPLETE_A09_VISUAL'
def validate(rows):
 cold,fp,gear,q,end=[rows[k] for k in ('cold','first_person','equipment','queued','retired')]
 for row in rows.values():
  assert row['supported'] and not row['unknown'] and not row['nonowning']
  assert row['assets']==row['fp']+row['equipment']
 assert all(not v for k,v in cold.items() if k!='supported')
 assert fp['fp']==fp['assets']==1 and fp['queued']==fp['queue_bytes']==0
 assert gear['equipment']==2 and gear['fp']==1 and gear['queued']==gear['queue_bytes']==0
 assert gear['tables']>fp['tables']>0 and gear==end
 for k in ('controls','payload'):assert gear[k]==3*fp[k]>0
 assert q['queued']==6 and q['queue_bytes']>0 and q==dict(gear,queued=6,queue_bytes=q['queue_bytes'])
refs=[ref(b/'registration.json')]
runs=[]
for name,cmd in spec['commands'].items():
 f=b/(name+'.outcome.json')
 t=read(f)
 refs.append(ref(f))
 assert t['command']==cmd and t['exit_code']==0 and t['source']==reg['source']['sha256']
 assert t['log']==ref(b/(name+'.log')) and 0<t['seconds']<=spec['timeout_seconds'][name]
 assert t['exe']==ref(r/spec['commands']['driver'][0])
 if name=='build':continue
 assert t['report']==ref(Path(cmd[-1]))
 refs.append(t['report'])
 report=read(Path(cmd[-1]))
 assert report['status']==report['legacy_loose_queue_controls']['status']=='PASS'
 assert len(report['legacy_loose_queue_controls']['draws'])==11
 assert [x['phase'] for x in report['rows']]==['baseline','wrong_intensity','restored','studio']*2+['gui_prefab_icon']
 validate(report['legacy_owners'])
 runs.append({k:report[k] for k in ('driver','version','legacy_owners')})
assert runs[0]==runs[1] and runs[0]['driver']
for k in ('controls','payload','tables','queued','unknown'):
 bad=deepcopy(runs[0]['legacy_owners'])
 bad['queued'][k]+=1
 try:validate(bad)
 except AssertionError:continue
 raise AssertionError(k)
result=dict(**runs[0],source=reg['source']['sha256'],refs=refs,repetitions=2,rejections=5)
v=dict(status='PASS_A09_LEGACY',result=result)
out=b/'verification.json'
if out.exists():assert read(out)==v
else:save(out,v)
print(v['status'],runs[0]['driver'])
