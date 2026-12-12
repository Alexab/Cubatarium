from pathlib import Path
import json,sys,hashlib,subprocess,os,time,shutil
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/j30-desktop-r1'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_J30_DESKTOP_2026_12_12.json'
if not __debug__:raise RuntimeError('requires assertions')
sys.path.insert(0,str(r/'tools'))
from engine_build_provenance import source_snapshot,validate_record
spec=read(contract)
reg=read(b/'registration.json')
snapshot=source_snapshot(r)
assert reg==dict(contract=ref(contract),source=snapshot)
prior=Path(spec['prior']['path'])
w=read(prior)
assert ref(prior)==spec['prior'] and w['status']=='PASS_COMMITTED_J29_RELEASE' and w['head']==spec['head']
assert read(prior.parent/'registration.json')['source']==snapshot
proof=prior.parent/'verification.json'
assert ref(proof)==w['verification']
previous=read(proof)
assert previous['source']==snapshot['sha256'] and previous['status']=='PASS_J29_RELEASE'
for item in previous['references']+list(previous['binary'].values()):
 assert ref(Path(item['path']))==item
consumers=previous['result']
assert [consumers[x] for x in ('targets','tests','routes','reports')]==[22,25,77,66]
commands=read(Path(previous['contract']['path']))['routes']
assert {'storage','owner','world','U07','envelope'}<=commands.keys()
assert all('U%02d'%i in commands for i in range(1,15))
assert sum(k.startswith('bound-') for k in commands)==9
exe=r/'bin/Cubatarium.exe'
record=read(b/'release-provenance.json')
assert record==read(r/'build/desktop-msvc/release-provenance.json')
validate_record(record,snapshot,exe)
assert record['git_sha']==spec['head'] and record['command']==spec['expected'].split()
refs=[ref(b/'registration.json'),ref(b/'release-provenance.json'),ref(proof)]
times={}
for i,name in enumerate(('desktop','consumers')):
 outcome=b/(name+'.outcome.json')
 q=read(outcome)
 assert q['command']==spec['commands'][i].split() and q['exit_code']==0 and 0<q['seconds']<=spec['timeout_seconds'][i]
 times[name]=q['seconds']
 log=b/(name+'.log')
 refs.extend([ref(outcome),ref(log)])
 assert ('Release provenance:' if not i else 'PASS_J29_RELEASE') in log.read_text(errors='replace')
status='PASS_J30_DESKTOP'
v=dict(status=status,source=snapshot['sha256'],contract=ref(contract),references=refs,
 result=dict(executable=ref(exe),source=snapshot['sha256'],head=spec['head'],command=record['command'],times=times,consumers=consumers))
out=b/'verification.json'
if out.exists():assert read(out)==v
else:save(out,v)
print(status,v['result']['executable'],times)
