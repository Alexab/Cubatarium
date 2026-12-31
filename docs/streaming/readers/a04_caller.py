from pathlib import Path
import json,sys,hashlib,subprocess,os,time,shutil
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/a04-caller-r2'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_A04_CALLER_R2_2026_12_13.json'
sys.path.insert(0,str(r/'tools'))
from engine_build_provenance import source_snapshot
spec=read(contract)

if not __debug__:raise RuntimeError('Assertions required')
from engine_build_provenance import validate_record
from engine_smoke_run import world_fingerprint
reg=read(b/'registration.json')
assert reg['contract']==ref(contract) and reg['source']==source_snapshot(r)
assert reg['config']==spec['config']==ref(r/'bin/config.json')
assert reg['source_world_sha256']==spec['source_world_sha256']==world_fingerprint(r/spec['world'])
for k in ('prior','previous','failure','failed_log'):
 assert spec[k]==ref(Path(spec[k]['path']))
prior=read(Path(spec['prior']['path']))
assert prior['head']==spec['head'] and prior['A03_complete'] and prior['clean']
assert read(Path(spec['failure']['path']))['exit_code']==1
assert 'C7589' in Path(spec['failed_log']['path']).read_text(errors='replace')
outcomes={}
for name,cmd in spec['commands'].items():
 f=b/(name+'.outcome.json')
 q=read(f)
 assert q['command']==cmd and 0<q['seconds']<=spec['timeout_seconds'][name]
 assert q['exit_code']==(2 if name in ('lease','reapply') else 0)
 for k in ('source','config','source_world_sha256'):assert q[k]==reg[k]
 outcomes[name]=ref(f)
record=read(b/'release-provenance.json')
assert record==read(r/'build/desktop-msvc/release-provenance.json')
validate_record(record,reg['source'],r/'bin/Cubatarium.exe')
assert record['git_sha']==spec['head'] and record['command']==spec['expected'].split()
actions=read(b/'actions.json')
assert actions==read(b/'repeat.json') and actions['status']=='PASS'
assert actions['pack_aliases'][0]==7 and actions['pack_aliases'][1]>0
assert actions['preflight']==actions['pack_join']+[7] and actions['preflight'][1]-actions['preflight'][0]==80
ops=read(b/'operations.json')
assert ops['status'].startswith('PASS') and ops['query_allocate0']
refs=[ref(b/k) for k in ('registration.json','release-provenance.json','actions.json','repeat.json','operations.json')]
checks={}
for name,folder,n in [('lease','roots',1),('reapply','forced',2)]:
 verdict=b/name/'smoke-verdict.json'
 refs.append(ref(verdict))
 components=read(verdict)['components']
 untested=['route','inspection','visual','fixture_opaque_depth','performance']
 assert [k for k,x in components.items() if x['status']=='UNTESTED']==untested
 for key in ('runtime','startup','observation','build_provenance','normal_shutdown','generation_shutdown'):
  assert components[key]['status']=='PASS'
 assert all(x['status'] in ('PASS','UNTESTED') for x in components.values())
 assert components['runtime']['exit_code']==0 and components['build_provenance']['record_sha256']==ref(b/'release-provenance.json')['sha256']
 def rows(k):
  f=b/folder/(k+'.txt')
  refs.append(ref(f))
  return [list(map(int,l.split())) for l in f.read_text().splitlines()]
 entry=rows('apply-entry')
 assert [j[:3] for j in entry]==[[1,0,1],[3,2-n,1]]
 assert all(j[8:10]==[511,0] for j in entry)
 plan=rows('pack-preflight')
 join=rows('pack-join')
 live=rows('apply-live')
 wrappers=rows('apply-wrappers')
 progress=rows('pack-progress')
 construction=rows('construction')
 assert len(plan)==len(join)==len(progress)==n
 assert len(live)==len(wrappers)==len(construction)==2
 assert [z[1:3] for z in construction]==[[1,4],[n-1,4*(n-1)]]
 for i,(j,m,initial) in enumerate(zip(join,plan,entry)):
  assert m[3:6]==[live[i][-1],wrappers[i][-1],progress[i][2]]
  assert progress[i][2]==progress[i][3]
  assert len(m)==12 and len(j)==13 and j[:3]==[1,1,255] and j[3]>=j[4]>0
  assert m[0]==sum(m[2:11]) and m[1]==j[5]>=m[2] and m[1]-m[2]<=m[10]
  assert m[3]>0 and m[4]>0 and m[6]==j[6] and m[7]==j[8] and m[11]==j[9]
  assert m[8]==(0 if j[9] else j[7]) and m[9:11]==j[10:12] and m[10]==initial[7]
  assert j[12]==m[0]+j[3]
 checks[name]=dict(caller=plan,joined=join,untested=untested)
result=dict(checks=checks,actions=actions['preflight'],aliases=actions['pack_aliases'],outcomes=outcomes,refs=refs,source=reg['source']['sha256'])
verification=dict(status='PASS_A04_CALLER',result=result)
out=b/'verification.json'
if out.exists():assert read(out)==verification
else:save(out,verification)
print(verification['status'],actions['preflight'])
