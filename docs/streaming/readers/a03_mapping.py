from pathlib import Path
import json,sys,hashlib,subprocess,os,time,shutil
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/a03-mapping-r1'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_A03_MAPPING_2026_12_13.json'
sys.path.insert(0,str(r/'tools'))
from engine_build_provenance import source_snapshot
spec=read(contract)

files=["ENGINE_REMEDIATION_REMAINING_PLAN_2026_12_03.json","ENGINE_REMEDIATION_WORK_PACKAGES_2026_11_20.json","ENGINE_REQUIREMENT_EVIDENCE_INDEX_2026_11_20.json","S4_02_QUEUE_OUTCOME_LEDGER_2026_11_21.json"]
sys.stdout.reconfigure(encoding='utf-8')
p,w,e,q=[read(d/k) for k in files]
a=p['steps'][2]
x=read(d/a['source_refs'][1].split('/')[-1])

prior=Path(spec['prior']['path'])
old=prior.parent
doc=read(Path(read(prior)['receipt']['path']))
v=doc['result']
def group(k):return read(Path(v['prior_sources'][k]['receipt']['path']))['result']
if not __debug__:
 raise RuntimeError("Run with assertions enabled")
assert source_snapshot(r)['sha256']==spec['source']==v['source']
assert ref(prior)==spec['prior'] and read(prior)['head']==spec['head'] and read(prior)['clean']
assert read(prior)['receipt']==a['ingress_sources']['receipt']==ref(Path(read(prior)['receipt']['path']))
assert doc['verification']==ref(old/'verification.json') and v==read(old/'verification.json')['result']
subprocess.run(['git','merge-base','--is-ancestor',spec['head'],'HEAD'],check=True)
run=subprocess.run([sys.executable,'-B',str(d/'readers/a03_ingress.py')],stdout=subprocess.PIPE,text=True,timeout=120,check=True)
assert run.stdout.startswith('PASS_A03_INGRESS')
assert v['untested']==v['forced_untested']==['route','inspection','visual','fixture_opaque_depth','performance']
deps={}
for c in p['steps']:
 key=c['id']
 if key not in spec['dependencies']:continue
 path=Path(c['closure_receipt']['path'])
 assert c['status']=='COMPLETE' and ref(path)['sha256']==c['closure_receipt']['sha256']
 parent=read(path)
 assert parent['status'].startswith('PASS')
 deps[key]=dict(receipt=ref(path))
 if key=='A01':
  assert parent[key]=='COMPLETE'
  continue
 proof=parent['required_postcommit_witness']
 wit=read(Path(proof['path']))
 assert wit['status']==proof['status'] and wit['clean'] and wit['receipt']['sha256']==ref(path)['sha256']
 if key=='A02':assert wit['cases_pass']==wit['cases_total']==30
 else:assert wit[key+'_complete']
 deps[key]['proof']=ref(Path(proof['path']))
assert list(deps)==spec['dependencies']
joint=read(Path(deps['A08']['receipt']['path']))['result']['joint']
def recovered(event):
 return event['active']==event['queued_after']==1024 and all(event[k] is True for k in
  ('refused','paused','readmitted','resumed','installed','retired'))
assert recovered(joint)
for key in ('paused','refused','readmitted','resumed','retired'):
 assert not recovered(dict(joint,**{key:False}))
refresh=d/'S4_02_A03_MAPPING_REFRESH_2026_12_13.json'
reg=read(refresh)
assert reg['parent']==ref(contract) and reg['executable']==ref(Path(reg['executable']['path']))
outcomes={}
for k,cmd in reg['commands'].items():
 f=b/(k+'.outcome.json')
 j=read(f)
 assert j['command']==cmd and j['exit_code']==0 and j['source']==spec['source'] and j['report']==ref(b/(k+'.json'))
 outcomes[k]=ref(f)
worker=read(b/'catalog-worker-sources.json')
counts=worker['counts']
assert worker['status']=='PASS' and counts==read(Path(a['worker_sources']['receipt']['path']))['result']['counts']
save_reports=read(Path(a['save_sources']['receipt']['path']))['result']['reports']
assert worker['saves']==save_reports['catalog-worker-sources']
terrain=read(b/'terrain-save-admission-source.json')
assert terrain['status']=='PASS_SCOPED_N11_II_I05_SAVE_ADMISSION' and terrain['actual_write_failure_and_quiet_retry']
life=terrain['catalog_lifecycle']
assert {k:{f:j[f] for f in ('sessions','session_catalogs','signatures','save_slots')} for k,j in life.items()}==save_reports['terrain-save-admission-source']
assert len(v['prior_sources'])==48 and set(v['prior_sources'])==set().union(*(set(j['prior']) for j in v['row_inputs'].values()))
assert spec['cases']==a['case_ids']==list(v['row_inputs'])==[j['id'] for j in x['owner_rows']]
observations={}
for folder in ('roots','forced'):
 for phase in ('menu','in-game'):
  snap=read(old/folder/(phase+'.json'))
  assert snap['row_controls']==[18,18,True] and snap['callback_controls']==[45,45,7,8,True]
  inputs=snap['current_inputs']
  assert inputs['mask']==511 and not inputs['history'] and inputs['coverage']==0 and not snap['whole_supported']
  t=snap['threads']
  assert all(t['checks'].values()) and len(t['weak_sizes'])==6
  assert t['weak_bytes']==sum(t['weak_sizes'])*t['names']
  assert t['names']==t['workers']+t['callers']+t['extra']
  observations[folder+'/'+phase]=snap['member_projection']['slots']
  assert not snap['member_projection']['caller_known'] and not snap['member_projection']['source_known']
  assert len(observations[folder+'/'+phase])==18
assert v['versions']['registry_aliases']==[1,1,8] and v['versions']['biomes_retired'] and v['versions']['retired_bytes']==0
co=v['producer']['cooperative']
assert co['workers']==4 and co['queued_requests']==co['completed_results']==8 and co['cancelled_payloads']==co['final_text']==0
gl=group('proof')['reports']['gl']
assert (gl['leases'],gl['reset_leases'])==(2,1)
h=group('joint')['reports']['history']
assert h['escaped']==1 and h['construction']==2 and h['retired'] and not h['whole_history']
assert v['candidate_controls']['depth']==4 and all(v['candidate_controls'].values())
rules={
 'G01':'Active content publication holds three handles through swap. Registry and diagnostics follow pack identity.',
 'G02':'Launcher roots and live wrappers follow actual resource identities until replacement or last caller release.',
 'G03':'World settings, templates and populator copies follow world and task lifetime. Shared catalog versions charged once.',
 'G04':'Escaped biome keys pin a registry beyond old pack expiry. Shared keys alias it until final release. Reject detached owners.',
 'T01':'Admission credits bound dispatch. Pins and reader payload retire before the work slot is returned.',
 'T02':'One caller plus supplied pool and replacement workers. Reader and pin cells live until thread cleanup.',
 'T03':'Pipeline weak controls and text copies are separate thread factors, no extra strong slots. Charge per thread until exit.',
 'T04':'Count actual attached pools and construction overlap separately, including cancelled pools until reset. No extra strong slots.',
 'RQ01':'Cooperative callable retains inputs independently of shared credits. Completion drops payload, cancellation retains pool only.',
 'RQ02':'Mesh results retain both versions through handoff. Require positive installed queue limit. Returned owners move to caller.',
 'RQ03':'Relight result and certificate share captured catalog. Bound installed queue separately from returned result until release.',
 'R01':'Field contexts retain stale proofs until eviction. World memo and weak entries have separate bounds.',
 'R02':'Cache cells and binding leases share catalog identities across packed and Cross ranges. Release on final binding drop.',
 'R03':'Capture, awaiting and GPU work retain inputs until completion or retirement. Track caller copies outside the queue.',
 'R04':'Backend CPU ownership survives invalidation and reset while a lease exists. Deduplicate cache aliases through final callback.',
 'R05':'Published geometry and memoized no-surface proofs hold catalogs through replacement, including returned proofs.',
 'R06':'Receipt capacity plus signatures and cooperative save sessions. Reset retires session catalog, retry preserves pending edit.',
 'P01':'Callers, callbacks, escaped roots and typed construction intervals supplement idle slots. Match transfer to publication once. Reject stale or overlapping intervals.'
}
def row(i,j):
 key=j['id']
 ev=v['row_inputs'][key]
 slots={k:[entry[10+i] for entry in pair] for k,pair in v['entries'].items()}
 assert slots==ev['slots'] and ev['prior']
 return dict(id=key,binding=j['source_count_binding'],families=j['input_families'],lifetime=rules[key],prior=ev['prior'],apply=slots,native={k:s[i] for k,s in observations.items()})
rows=[row(i,j) for i,j in enumerate(x['owner_rows'])]
cycles=v['producer']['retirement']['cycles']
def valid(seq,c,events):
 return (len(seq)==18 and all(item==row(i,j) for i,(item,j) in enumerate(zip(seq,x['owner_rows'])))
  and c['mesh']==11 and c['relight']==3 and c['completed_roots']==2*c['mesh']+c['relight']
  and c['returned_relight']==1 and c['shared_roots']==32 and c['coop_roots']==52
  and c['workers']==36 and c['cancelled_workers']==28 and c['reset_workers']==24 and c['retired_pools']==3
  and len(events)==8 and all(t['all_payloads_retired'] and t['pair_destroyed']==1 and t['cancellation_callback_valid'] for t in events))
assert valid(rows,counts,cycles)
for i in range(18):
 assert not valid(rows[:i]+rows[i+1:],counts,cycles)
 assert not valid(rows[:i]+[rows[i-1]]+rows[i+1:],counts,cycles)
 assert not valid(rows[:i]+[dict(rows[i],prior=rows[i-1]['prior'])]+rows[i+1:],counts,cycles)
for k in ('mesh','relight','retired_pools','returned_relight'):
 assert not valid(rows,dict(counts,**{k:0}),cycles)
assert not valid(rows,counts,[dict(cycles[0],all_payloads_retired=False)]+cycles[1:])
assert not valid(rows,counts,cycles[:-1])
result=dict(mapping=rows,dependencies=deps,ingress=ref(prior),source=spec['source'],outcomes=outcomes,counts=counts,producer_rows=v['producer_rows'],construction=v['ingress'],controls=v['candidate_controls'],prior_groups=len(v['prior_sources']),untested=v['untested'],history_known=False,operation_admission=False)
ver=dict(status='PASS_A03_MAPPING',result=result)
out=b/'verification.json'
if out.exists():assert read(out)==ver
else:save(out,ver)
print(ver['status'],len(rows),len(deps),len(v['prior_sources']))
