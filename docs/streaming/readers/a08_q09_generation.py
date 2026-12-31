from pathlib import Path
import json,sys,hashlib,subprocess,os,time,shutil
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/a08-q09-generation-r2'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_A08_Q09_GENERATION_R2_2026_12_13.json'
sys.path.insert(0,str(r/'tools'))
from engine_build_provenance import source_snapshot
spec=read(contract)
paths=["src/Test/GenerationSchedulerSourceFixture.h","src/Test/CatalogWorkerRetirementTest.cpp","src/Test/GenerationColumnSourceTest.cpp"]
def fixtures():return [ref(r/k) for k in paths]
reg=dict(contract=ref(contract),source=source_snapshot(r),fixtures=fixtures())
if not __debug__:raise RuntimeError('requires assertions')
assert reg==read(b/'registration.json')
prior=Path(spec['prior']['path'])
assert ref(prior)==spec['prior'] and read(prior)['head']==spec['head']
assert read(prior)['status']=='PASS_COMMITTED_A07_MAPPING' and read(prior)['A07_complete']
refs=[ref(b/'registration.json')]
reports={}
assert list(spec['commands'])==['build','scheduler','ownership','progress','control','retirement','repeat','extent']
for name,cmd in spec['commands'].items():
 outcome=b/(name+'.outcome.json')
 q=read(outcome)
 assert q['command']==cmd and q['exit_code']==0 and 0<q['seconds']<=spec['timeout_seconds'][name]
 refs.extend([ref(outcome),ref(b/(name+'.log'))])
 if name!='build':
  assert cmd[-1]==str(b/(name+'.json'))
  refs.append(ref(Path(cmd[-1])))
  exe=ref(Path(cmd[0]))
  if exe not in refs:refs.append(exe)
  reports[name]=read(Path(cmd[-1]))
def verify(z):
 assert z['status']=='PASS_SCOPED_N10_II_G05_G06_SOURCE_AND_OWNER_LIMITS'
 assert all(z['boundary_checks']) and len(z['checks'])==8 and all(x['passed'] for x in z['checks'])
 cases={x['id']:x['detail'] for x in z['checks']}
 req=z['requested']
 assert req['owners']['queued']==req['owners']['active']==1024
 assert req['owners']['state_capacity']==2048 and req['owners']['result_capacity']==8
 assert not cases['G05.1']['below_live']['counts_complete']
 assert cases['G05.4']['query_requests']==0
 h=cases['G06.1']['storage']
 for phase,x in {**h,**{k:z[k] for k in ['requested','active','cancelled','released']}}.items():
  owner=x['owners']
  assert owner['counts_complete'] and owner['ready']<=owner['retained']<=8
  assert x['settings']<=x['settings_limit'] and x['settings_limit']>=16*1024**2
  assert x['ready_bytes']<=x['live']<=x['reserved']<=x['buffer_limit']
  assert x['buffer_limit']>=128*1024**2
  size=8*x['slot_width']
  assert x['slots']==size+39*(size>=4096)
  if phase!='requested':assert x['tracked']
  if phase!='install':assert not x['tick_count'] and not x['tick_capacity_bytes']
 mixed=h['mixed']
 assert mixed['owners']['queued']==2 and mixed['owners']['ready']==7 and mixed['running']==1
 assert mixed['owners']['retained']==8 and mixed['live']>mixed['ready_bytes']>0
 assert h['full']['owners']['columns_sum']==192 and h['full']['owners']['columns_max']==24
 assert h['full']['ready_bytes']==h['full']['live']>0 and h['full']['owners']['ready']==8
 assert h['pressure']['owners']['retained']==7 and h['pressure']['owners']['queued']==3
 assert h['install']['tick_count']==8 and h['install']['tick_capacity_bytes']==8*x['slot_width']
 assert h['recaptured']['owners']['columns_sum']==169
 for phase in [h['retired'],z['released']]:
  assert not any(phase[k] for k in ['controls','settings','reserved','live','ready_bytes','running','waiting'])
 assert z['active']['live']==z['cancelled']['live']>0 and z['cancelled']['owners']['retained']==1
 return dict(storage=h,requested=req,active=z['active'],cancelled=z['cancelled'],released=z['released'])
for item in [spec['previous']['contract'],*spec['previous']['files']]:assert ref(Path(item['path']))==item
runs=[]
for name in ['scheduler','repeat']:
 z=reports[name]
 observed=verify(z)
 mixed=observed['storage']['mixed']['owners']
 assert mixed['source_unknown']==1 and not mixed['outputs_complete'] and mixed['source_known']==7
 stock=z['stock']
 assert stock['planned_columns']>=stock['final_columns']==192
 pending,full,end=[stock[k] for k in ['pending','full','retired']]
 assert pending['waiting']==1 and pending['running']==pending['pool_workers']
 assert pending['owners']['ready']==7 and pending['owners']['queued']==1
 assert pending['owners']['source_preparing']==1 and pending['owners']['source_leased']==8
 assert full['owners']['ready']==8 and full['owners']['source_known']==8 and full['live']==full['ready_bytes']>0
 assert not any(end[k] for k in ['settings','controls','live','reserved','running','waiting'])
 assert not end['owners']['source_leased'] and not end['owners']['queued']
 runs.append(dict(stock=stock,**observed))
for k in ['ownership','control','progress','retirement']:assert reports[k]['status']=='PASS'
o=reports['ownership']
assert o['overlap_live_budget_bytes']==2*o['single_result_requested_bytes']+o['scratch_requested_bytes']<o['overlap_reserved_bytes']
assert o['overlap_ready_all_bytes']==2*o['overlap_ready_in_budget_bytes'] and o['retired_live_bytes']==0
p=reports['progress']
assert all(p[k] for k in ['resident_progress','exact_same_capacity_retry','no_regeneration_while_blocked','original_cold_successor','owners_retired'])
assert p['ready_slot_heap_bytes']==runs[0]['storage']['full']['slots'] and not p['ready_buffer_heap_after_retirement']
c=reports['control']['cases']
assert len(c)==4 and all(x['exact_retry_committed'] and x['same_request_queued'] and not x['work_after_idle'] for x in c)
ret=reports['retirement']
assert ret['cohort_debt0'] and ret['exact_successor_committed'] and ret['constructor_exact_retry']
assert len(ret['cycles'])==8 and all(x['all_payloads_retired'] and x['cancellation_callback_valid'] for x in ret['cycles'])
z=reports['extent']
assert all(z['boundary_checks']) and len(z['cases'])==4 and all(x['passed'] for x in z['cases'])
assert z['boundary']['contained'] and 1<z['boundary']['columns']<=z['boundary']['source']['columns_upper']==24
result=dict(scheduler=runs[0],extent=z['boundary'],ownership=o,progress=p,retirement_cycles=len(ret['cycles']),controls=len(c))
v=dict(status='PASS_A08_Q09_GENERATION',result=result,repeat=runs[1],previous=spec['previous'],refs=refs)
out=b/'verification.json'
if out.exists():assert read(out)==v
else:save(out,v)
print(v['status'])
