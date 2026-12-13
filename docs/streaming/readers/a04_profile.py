from pathlib import Path
import json,sys,hashlib,subprocess,os,time,shutil
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/a04-profile-r1'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_A04_PROFILE_2026_12_13.json'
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
for k in ('prior',):
 assert spec[k]==ref(Path(spec[k]['path']))
prior=read(Path(spec['prior']['path']))
assert prior['head']==spec['head'] and prior['status']=='PASS_COMMITTED_A04_MERGE' and prior['clean']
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
assert actions['merge_transition']
assert actions['profile_controls']==dict(rows=18,families=9,drift=True,recovered=True)
worldowned=read(b/'worldowned.json')
assert worldowned['status']=='PASS' and worldowned['ordinary_equality_checks']==48
supplement=read(d/'S4_02_A04_PROFILE_PRODUCERS_2026_12_13.json')
assert supplement['parent']==ref(contract) and supplement['source']==reg['source']['sha256']
assert ref(Path(supplement['exe']['path']))==supplement['exe']
for k,cmd in supplement['commands'].items():
 assert read(b/(k+'.outcome.json'))==dict(command=cmd,source=supplement['source'],exit_code=0,report=ref(b/(k+'.json')))
workersReport=read(b/'catalog-worker-sources.json')
assert workersReport['status']=='PASS'
counts=workersReport['counts']
assert [counts[k] for k in ('mesh','relight','cooperative','completed_roots','cancelled_workers','reset_workers','retired_pools')]==[11,3,4,25,28,24,3]
grid=read(b/'terrain-grid-text-keys.json')
assert grid['status']=='PASS_EXACT_TEXT_KEYS_DIRECT_WORKER_REFUSAL_AND_PRICE'
assert grid['direct_change_rejected'] and grid['worker_change_rejected']
assert grid['worker_fields']==[0,1,2] and not grid['worker_query_allocations']
assert len(grid['direct_fields'])==4 and all(j['requests'][i]>4096 and not j['query_allocations'] for i,j in enumerate(grid['direct_fields']))
assert grid['copy_refusals']==[dict(attempts=i+1,cutoff=i) for i in range(4)]
refs.append(ref(b/'worldowned.json'))
whole=read(b/'whole.json')
refs.append(ref(b/'whole.json'))
assert whole['status']=='PASS_WHOLE_OPERATION_PAYLOAD_SOURCE' and not whole['failures']
assert whole['ordinary_known_without_observer'] and not whole['unsupported_entry_known']
assert whole['no_early_whole'] and whole['overflow_final']['overflow'] and not whole['overflow_final']['supported']
assert whole['missing_family_refusal_count']==8 and whole['ordinary_source']['coverage']==255
assert len(whole['checks'])==9 and all(item['passed'] for item in whole['checks'])
assert len(whole['refusals'])==7 and all(item['passed'] and item['retry'] for item in whole['refusals'])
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
 transitions=rows('merge-history')
 assert len(transitions)==n
 for row,initial in zip(transitions,entry):
  start,primary,worldgen,end,payload,child,upper,locked,cache,phases,committed,caches,old,shared=row
  assert [primary,worldgen,end]==[start+1,start+2,start+3]
  assert locked==payload>0 and cache==child and upper==max(initial[30],payload+child)
  assert phases==2 and committed==1 and caches==1+int(old and not shared)
  assert not shared or old
 profiles=rows('rebuild-profile')
 workers=rows('owner-domain')
 assert len(profiles)==n and len(workers)==2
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
  profile=profiles[i]
  mask,families,slots,text,world,registry,actual,retained,final,known,worldText,verified,extra,callers=profile[:14]
  assert mask==verified==2**18-1 and families==2**9-1 and known==callers==1 and extra==0
  assert slots==initial[6]==sum(initial[10:28])==workers[i][20]
  assert world==initial[32] and text==max(worldText,initial[36])
  assert registry==sum(transitions[i][4:6])
  assert m[0]+registry+world<=actual<=m[0]+registry+world+worldText
  perRoot=max(*initial[28:37],transitions[i][6],text)
  assert retained==slots*perRoot+sum(workers[i][12:14])*text+sum(live[i][5:8])
  assert actual<=retained and final==retained-registry+j[3] and final>=j[12]
  assert len(profile)==19 and profile[14]==1 and profile[-1]==workers[i][19]
  assert construction[i][6:9]==[1,1,1]
 checks[name]=dict(profiles=profiles,transitions=transitions,caller=plan,joined=join,untested=untested)
result=dict(checks=checks,actions=actions['preflight'],aliases=actions['pack_aliases'],outcomes=outcomes,refs=refs,source=reg['source']['sha256'])
verification=dict(status='PASS_A04_PROFILE',result=result)
out=b/'verification.json'
if out.exists():assert read(out)==verification
else:save(out,verification)
print(verification['status'],actions['preflight'])
