from pathlib import Path
import json,sys,hashlib,subprocess,os,time,shutil
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/a07-mapping-r1'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_A07_MAPPING_2026_12_13.json'
sys.path.insert(0,str(r/'tools'))
from engine_build_provenance import source_snapshot
spec=read(contract)
if not __debug__:raise RuntimeError('requires assertions')
def git(*args):return subprocess.check_output(['git',*args])
def blob(h,path):return git('show',h+':'+Path(path).relative_to(r).as_posix())
def check(f):
 path=Path(f['path'])
 assert ref(path)==f,path
 return read(path)
source=source_snapshot(r)
assert read(b/'registration.json')==dict(contract=ref(contract),source=source)
p,w,e,q=[json.loads(blob(spec['head'],d/name)) for name in spec['files']]
a=p['steps'][6]
assert a['id']=='A07' and a['case_ids']==spec['original'] and a['acceptance']==spec['criteria']
assert a['attempt_log']==spec['receipts'] and len(spec['receipts'])==4
assert [x for x in q['rows'] if x['queue'] in ('Q08','Q10')]==spec['cases']
parents={}
results={}
for key,entry in list(zip(['A05','A06'],p['steps'][4:6]))+list(zip(['q08_queues','q08_async','q10_delivery','q10_pending'],spec['receipts'])):
 witness=Path(entry['required_postcommit_witness']['path'])
 h=read(witness)
 receipt=check(h['receipt'])
 proof=check(h['verification'])
 assert h['clean'] and h['status']==entry['required_postcommit_witness']['status']
 assert receipt['verification']==h['verification'] and receipt['result']==proof['result']
 assert receipt['status']==proof['status']
 contract_doc=check(receipt['contract'])
 assert ref(Path(receipt['reader']['path']))==receipt['reader']
 git('merge-base','--is-ancestor',h['head'],spec['head'])
 for f in h['tracked']:
  path=Path(f['path'])
  raw=blob(h['head'],path)
  if f['sha256'] not in [hashlib.sha256(buf).hexdigest() for buf in [raw,raw.replace(b'\n',b'\r\n')]]:
   assert ref(path)==f and raw==path.read_bytes().replace(b'\r\n',b'\n'),path
 superseded=[]
 if key.startswith('q'):
  assert a[key]==entry and entry['receipt']==h['receipt'] and entry['status']==receipt['status']
  assert git('rev-parse',h['head']+'^').decode().strip()==last
  assert contract_doc['head']==last and contract_doc['prior']==parents[prev]['witness']
  for f in proof['refs']:
   path=Path(f['path'])
   if ref(path)!=f:
    assert key.startswith('q08') and path.name=='world_owned_storage_test.exe'
    superseded.append(f)
  for name,cmd in contract_doc['commands'].items():
   outcome=read(witness.parent/(name+'.outcome.json'))
   assert outcome['command']==cmd and outcome['exit_code']==0 and outcome['seconds']<=contract_doc['timeout_seconds'][name]
 else:
  assert entry['status']=='COMPLETE' and entry['closure_receipt']==h['receipt']
 parents[key]=dict(receipt=h['receipt'],witness=ref(witness),head=h['head'],superseded=superseded)
 results[key]=proof['result']
 last=h['head']
 prev=key
assert last==spec['head'] and parents[prev]['witness']==spec['prior']
assert results['A05']['phase_counts']==[8]*4 and results['A06']['work']==8
assert ref(Path(spec['exe']['path']))==spec['exe'] and spec['exe'] in proof['refs']
assert read(witness.parent/'registration.json')['source']==source
subprocess.run([sys.executable,'-B',str(d/'readers/a07_q10_pending.py')],check=True,timeout=90)
routes={}
refs=[]
for key,cmd in spec['commands'].items():
 report=b/(key+'.json')
 outcome=b/(key+'.outcome.json')
 z=read(outcome)
 assert z['command']==cmd and cmd[0]==spec['exe']['path'] and cmd[-1]==str(report)
 assert z['exit_code']==0 and 0<z['seconds']<=spec['route_timeout']
 refs.extend([ref(report),ref(outcome),ref(b/(key+'.log'))])
 routes[key]=read(report)
 assert routes[key]['status'].startswith('PASS')
assert [len(routes[k]['cases']) for k in ['queue','world','input','producer','id','retry']]==[4,4,30,4,5,3]
for k in ['queue','producer','id','retry']:assert all(x['passed'] for x in routes[k]['cases'])
queue,light,delivery,io=[results[k] for k in ['q08_queues','q08_async','q10_delivery','q10_pending']]
assert routes['queue']['storage']==queue['storage'] and routes['queue']['pending']==light['pending']
assert io['relight']==queue['overlap']==dict(upper=24431,lanes=[1,1,1,1,96,1])
pair=io['concurrent']
assert pair['read']['physical_loads']==1 and pair['save']['physical_writes']==2
joined=io['relight']['upper']+sum(x['backing']['exclusive'] for x in pair.values())
assert joined==27287 and pair['read']['backing']['shared_cancellation']==24
assert io['revision']['dirty_after_old'] and not io['revision']['dirty_after_current']
assert io['read']['mixed']['plans']+io['read']['mixed']['cooldowns']==256
assert io['save']['pressure']['second_wave']['physical_writes']==256
assert delivery['limits']==[256,256,1,1]
data=delivery['delivery']
assert data['joined']['combined_upper']==data['joined']['io_requested']+data['joined']['registry_upper']
assert data['cancel']['receipt_restore_handoff'] and data['cancel']['cancelled_before_publish']
for mode in ['normal','shared']:
 z=data[mode]
 assert z['joined_requested_bytes']==sum(z[k] for k in ['joined_local_bytes','shared_backing_bytes','queued_or_active_callable_bytes','queued_or_active_capture_bytes','pool_slots_bytes','completion_slots_bytes','returned_slots','returned_backing','disk_index_bytes'])
 assert z['joined_local_bytes']>=z['codec_input_bytes']+z['codec_output_bytes']+z['codec_scratch_bytes']
 history=z['delivery']
 assert [history[k]['credit_aliases'] for k in ['held','overlap','partial','successor','resumed','retired']]==[3,3,1,0,0,0]
 assert history['retired']['credits']==[0]*4 and history['resumed']['credits']==[1,1,1,0]
 assert history['overlap']['ready']==[1,1,0] and history['overlap']['credits'][1]==5
world=routes['world']
states=world['owner_inputs']['states']
assert [z['requests'] for z in states[:3]]==[96,96,0] and not world['query_attempts']
assert world['transport']['retired']==1 and world['transport']['unsupported_preserved']
assert routes['input']['negative_controls']==10 and not routes['input']['query_attempts']
for x in routes['input']['cases']:
 assert all(i<=j for i,j in zip(x['actual'],x['upper'])) and not x['query_attempts']
assert routes['id']['stale_install']==dict(examined=1,plans=0,rejected=1)
retry=routes['retry']['cases']
prefix=retry[1]['detail']
assert not prefix['ownership_gaps'] and len(prefix['prefixes'])==prefix['measured_prefixes']>0
assert all(x['logical_owners']==1 and x['credits_refunded'] and x['shape_preserved'] for x in prefix['prefixes'])
assert retry[2]['detail']['current_install']
prod=routes['producer']['cases'][0]['detail']
assert prod['idle_upper']==prod['completed_envelope']+prod['work_limit']+prod['returned_envelope']==137
assert light['held']['resumed_mask']==7 and not light['held']['terminal_slots']
assert light['pipeline']['retry_join_before']==light['pipeline']['retry_join_after']
# Current MSVC x64 Release layout, never import older byte totals.
layout=world['layout']
width=layout['result']
assert width==light['held']['vector']==912 and layout['spec']==272 and layout['admission']==168
assert world['cases'][1]['retained_world']==96 and world['cases'][1]['retained_generic']==97
assert world['cases'][3]['same_payload'] and world['cases'][3]['job_ids']==[2,3,4]
def buf(n,w):
 size=n*w
 return size+39*(size>=4096)
ceiling=prod['completed_envelope']
assert ceiling==128 and buf(ceiling,width)==light['resize']['slot_bytes']
assert 'DrainCompleted(/*max_per_frame=*/1)' in (r/'src/World/Core/World.cpp').read_text()
assert 'std::vector<T> drained(take);' in (r/'src/Core/Jobs/JobThreadPool.h').read_text()
assert 'kAsyncRelightRequestLimit = 96;' in (r/'src/World/Core/World.h').read_text()
assert 'kMaxCompletedSlots = 128;' in (r/'src/World/Lighting/AsyncRelightBuilder.h').read_text()
ring=buf(128,width)
resize=ring+buf(127,width)
drain=ring+width
assert resize==232638 and drain==117687
basis=[]
for key in ['Q08.WORLD_RELIGHT_REQUEST_ADMISSION','Q08.NORMALIZED_RELIGHT_PHASE_COMPOSITION','Q10.ACTIVE_CODEC_COMPOSITION','Q10.READY_OWNERSHIP','Q10.RETRY_INDEX']:
 record=next(x for x in e['entries'] if x['id']=='S4.02.LIMIT.'+key)
 path=d/record['certificate']
 src=read(path)
 basis.append(dict(id=key,reference=ref(path),scope=src['scope']))
 if key=='Q08.WORLD_RELIGHT_REQUEST_ADMISSION':
  lim=src['world_request_limit']
  assert lim['steady_owner_count']==96 and lim['peak_list_nodes_during_replay']==97 and lim['list_sentinels']==4
  assert lim['tracked_hash_requested_upper_including_growth_overlap']==98*48+buf(512,16)+buf(64,16)
  assert lim['world_produced_player_source_positions']==4096 and lim['pinned_24_section_target_vector_capacity_upper']==28
  # Two links and the current request per MSVC list node. Copies of the
  # retry payload in results and worker snapshots belong to their own terms.
  node=layout['spec']+16
  tracking=lim['tracked_hash_requested_upper_including_growth_overlap']
  request=101*node+97*max(buf(4096,12),12+2*buf(28,12))+tracking
  assert request==lim['mixed_24_section_list_and_tracking_index_requested_upper']+101*(node-lim['list_node_requested_bytes'])
 if key=='Q08.NORMALIZED_RELIGHT_PHASE_COMPOSITION':
  assert src['ordinary_requested_phase_bound']['slot_width']==744
policy=w['packages'][4]['steps'][5]
assert policy['id']=='S4.06' and policy['status']=='COMPLETE'
f=d/policy['acceptance_checkpoint']['path']
assert ref(f)['sha256']==policy['acceptance_checkpoint']['sha256'] and read(f)['status']=='PASS'
routes_by_id={'Q08-R1':'persisted certificates, compatibility and physical debt','Q08-C1':'signed coverage, promotion, player edit, boundary and visible mesh','Q08-C2':'reset, eviction, quiescence, transfer and restore','Q10-R1':'partial disk arrival and fluid invalidation','Q10-C1':'read pressure, cancellation, cooldown, expiry and retirement','Q10-C2':'stale save, cold latest, switch and failure recovery'}
mapping=[]
for row in spec['cases']:
 key=row['id']
 artifacts=[]
 for x in [row]+row.get('subcases',[]):
  assert x['status']=='REUSE'
  path=(d if x['id']=='Q08-C1.PLAYER' else r)/x['evidence']
  t=read(path)
  if x['id']=='Q08-C1.PLAYER':
   assert t['status']=='SCOPED_Q08_PLAYER_EDIT_QUEUE_STORAGE_ZERO_Q08_LIMITS_OPEN' and 'exactly zero' in t['allocation']
  else:
   assert t['status']=='PASS' or t['status'].startswith('SCOPED_PASS')
  if 'ledger_subcase' in t and x!=row:assert t['ledger_subcase']==x['id']
  if x['id']=='Q10-R1':
   fluid=t['fluid_partial_disk_arrival']
   assert fluid['invalidated_before_finalize'] and fluid['final_surface_current'] and not fluid['premature_render_ready']
  artifacts.append(dict(id=x['id'],original=ref(path)))
 mapping.append(dict(id=key,route=routes_by_id[key],records=artifacts,verdict='PASS'))
assert len(mapping)==6 and sum(len(x['records']) for x in mapping)==23
result=dict(world_limit=96,coarse_guard=137,layout=layout,ring=ring,distinct_resize=resize,one_drain=drain,
 request_node=node,request_list_and_tracking_mixed_24=request,io_limits=delivery['limits'],
 parked_queue_and_pending_exclusive=joined,shared_cancellation_separate=24,
 retry_prefixes=prefix['measured_prefixes'],revision=io['revision'],relight_held=light['held'],
 active_io={k:data[k]['joined_requested_bytes'] for k in ['normal','shared']},save_policy=ref(f))
v=dict(status='PASS_A07_MAPPING_REQUIRES_COMMITTED_WITNESS',contract=ref(contract),parents=parents,
 references=refs,basis=basis,mapping=mapping,criteria=spec['criteria'],result=result)
out=b/'verification.json'
if out.exists():assert read(out)==v
else:save(out,v)
print(v['status'],len(mapping),request,resize,joined)
