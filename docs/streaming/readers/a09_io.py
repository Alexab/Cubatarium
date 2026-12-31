from pathlib import Path
import json,sys,hashlib,subprocess,os,time,shutil
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/a09-io-r1'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_A09_IO_2026_12_13.json'
sys.path.insert(0,str(r/'tools'))
from engine_build_provenance import source_snapshot
spec=read(contract)

if not __debug__:raise RuntimeError('Assertions required')
reg=read(b/'registration.json')
assert reg['contract']==ref(contract) and reg['source']==source_snapshot(r)
assert reg['fixture']==ref(Path(spec['fixture']['path']))
def bound(obj):
 path=Path(obj['path'])
 assert ref(path)==obj
 return read(path)
prior=bound(spec['prior'])
assert prior['head']==spec['head'] and prior['status']=='PASS_COMMITTED_A09_WORLDS' and prior['clean']
for obj in spec['history']:bound(obj)
old={}
for key,obj in spec['a07'].items():
 receipt=bound(obj)
 expected=receipt['required_postcommit_witness']
 witness=read(Path(expected['path']))
 assert witness['status']==expected['status'] and witness['receipt']==obj and witness['clean']
 assert bound(receipt['verification'])['result']==receipt['result']
 old[key]=receipt['result']
refs=[ref(b/'registration.json')]
reports={}
for k,cmd in spec['commands'].items():
 path=b/(k+'.outcome.json')
 outcome=read(path)
 refs.append(ref(path))
 assert outcome['command']==cmd and outcome['source']==reg['source']['sha256']
 assert 0<outcome['seconds']<=spec['timeout_seconds'][k] and outcome['exit_code']==0
 assert outcome['exe']==ref(r/spec['commands']['io'][0]) and outcome['log']==ref(b/(k+'.log'))
 if k!='build':
  assert cmd[-1]==outcome['report']['path']
  reports[k]=bound(outcome['report'])
  refs.append(outcome['report'])
io=reports['io']
x=reports['delivery']
admit=reports['admission']
assert io['schema']=='async-io-engine-storage.v1' and io['status']=='PASS_ENGINE_IO_ONLY'
assert not any(k.startswith('windows_') for k in io) and io['active_worker_storage_complete'] is False
assert x['status']=='PASS_Q10_DELIVERY_OVERLAP' and admit['status']=='PASS_SCOPED_N11_I_ACTUAL_IO_CREDIT_SOURCE'
assert admit['source_limits']==old['DELIVERY']['limits']==[256,256,1,1]
assert admit['source_total_limit']==514 and all(admit['boundary_checks']) and not admit['query_requests']
for k in ('loads','writes','warmup'):
 assert admit[k]['status']=='PASS' and admit[k]['source_retired']['admitted']==[0]*4
save_queue=io['terrain_save_snapshot_queue']
wave=old['PENDING']['save']['pressure']['second_wave']
revision=old['PENDING']['revision']
assert revision['current']>revision['older'] and revision['dirty_after_old'] and not revision['dirty_after_current']
assert wave['batches']==wave['markers']==128 and wave['physical_writes']==wave['receipts']==256
for q in (save_queue,admit['writes']):
 n=q['limit']
 assert n==wave['physical_writes']==q['chunk_owners']==q['field_owners']
 assert q['queued_bytes']==n*q['snapshot_bytes'] and q['physical_byte_match']
 assert q['completed_without_snapshot'] and q['padded_retired_before_write'] and q['retired_credits']
 assert q['source_queued']['admitted']==q['source_returned']['admitted']==[0,n,0,0]
 assert q['source_retired']['admitted']==[0]*4
 assert q['returned_slot_request']==q['completed_slot_request']>0
snap=io['terrain_save_snapshots']
assert snap['proof_retired'] and not snap['held_padding_after_world_clear'] and snap['air_byte_match']
assert snap['refusals']==snap['attempts']>0 and snap['binary_and_json_byte_match']
assert snap['resident_bytes']==save_queue['snapshot_bytes']

for t,j in [(io,io['joined_execution']),(x,x['joined'])]:
 queued,completed,drained=[t[k] for k in ('queued','completed','drained')]
 assert queued['queued']==t['worker_stages']['entered']==[2,1,2,1,1,2]
 assert completed['completed']==[2,5,1] and completed['completed_backing']>0
 assert all(h['retained_supported'] and not h['unknown_jobs'] for h in (queued,completed,drained))
 assert drained['queued']==[0]*6 and drained['completed']==[0]*3
 assert not any(drained[k] for k in ('queued_backing','completed_backing','active','callable','shared_aliases'))
 assert drained['shared_blocks']==4 and 0<drained['shared_bytes']<completed['shared_bytes']
 assert j['foreign_root_controls'] and j['negative_controls'] and j['missing_and_foreign_delivery_rejected']
 assert j['registry_references']>1 and j['storage_references']>1 and j['disk_index_requested']>0
 assert j['io_requested']==sum(j[k] for k in ('callable_bytes','captured_backing','queue_slots','completion_slots','returned_slots','returned_backing','local_backing','shared_bytes','disk_index_requested'))
 assert j['combined_upper']==j['io_requested']+j['registry_upper']
 assert j['admitted_slots']==old['DELIVERY']['delivery']['joined']['admitted_slots']
 assert t['worker_stages']['flags_snapshot_retired_before_replace']
for mode,key in [('normal','active_codec_execution'),('shared','active_codec_shared_pool')]:
 for z in [io[key],x[mode]]:
  assert z['dedicated_writer']==(mode=='normal') and z['repeated_delivery_refused']
  assert z['admitted_slots']==old['DELIVERY']['delivery'][mode]['admitted_slots']
  assert z['participants']==z['read_workers']+2 and z['write_workers']==z['flag_workers']==1
  assert z['joined_requested_bytes']==sum(z[k] for k in ('joined_local_bytes','shared_backing_bytes','queued_or_active_callable_bytes','queued_or_active_capture_bytes','pool_slots_bytes','completion_slots_bytes','returned_slots','returned_backing','disk_index_bytes'))
  assert z['joined_local_bytes']>=z['codec_input_bytes']+z['codec_output_bytes']+z['codec_scratch_bytes']
  assert z['codec_stack_bytes']>0 and z['shared_credit_visible_in_partial']
 h=x[mode]['delivery']
 for phase in ('held','overlap','partial','successor','resumed','retired'):
  current=h[phase]
  previous=old['DELIVERY']['delivery'][mode]['delivery'][phase]
  for k in ('credits','held','ready','credit_aliases'):assert current[k]==previous[k]
  assert current['total']==current['backing']+current['index']
 assert h['retired']['returned_payload']==0 and h['retired']['returned_slots']==h['resumed']['returned_slots']>0
assert all(io[k] for k in ('unknown_scratch_controls','cancelled_pending_retired','normal_shutdown_drained','returned_owner_retired','receipt_queue_capacity_refused'))
assert [row['format'] for row in io['ordinary_codec']]==[1,2]
for row in io['ordinary_codec']:
 for mode in ('encode','decode'):
  c=row[mode]
  assert c['operation_peak']>=c['ordinary_live']==c['output']+c['scratch']>0
assert io['ordinary_failed_parse']['retired'] and io['ordinary_failed_parse']['peak']>0
for k,valid in [('valid',True),('mismatched_checksum',False)]:
 t=io['ordinary_receipt_temporaries'][k]
 assert t['decoded']==valid and t['peak']>=max(t['validation_peak'],t['checksum_peak'])>0
restore=io['ordinary_receipt_restore_queue']
assert all(restore[k] for k in ('full_replacement_without_allocation','cold_refusal_preserved_accounting','byte_refusal','retry'))
assert io['ordinary_flag_writer']['temporary_refusal_preserved'] and io['ordinary_flag_writer']['retry']
assert io['ordinary_flag_reader']['allocation_refusals']>0 and io['ordinary_read_registry']['retired']
assert io['ordinary_disk_index_commit']['physical_recovery'] and io['json_cancelled']['cancelled_before_publish']
pool=io['pool_lifetime']
assert pool['follows_normal_destruction'] and pool['native_exit_observed']
assert pool['launch_requests']==pool['workers']*pool['launch_request_per_worker']>0
launch=io['ordinary_worker_launch']
assert launch['retired'] and launch['supported'] and launch['refused_prefixes']>0
result=dict(refs=refs,source=reg['source']['sha256'],writes=save_queue['limit'],snapshot_bytes=save_queue['queued_bytes'],
            retained_after_drain=io['drained'],codec_windows=io['ordinary_codec'],workers=pool['workers'],
            joined=io['joined_execution'],prior_revision=[revision['older'],revision['current']],active_worker_storage_complete=False)
verification=dict(status='PASS_A09_IO',result=result)
out=b/'verification.json'
if out.exists():assert read(out)==verification
else:save(out,verification)
print(verification['status'],result['writes'],result['snapshot_bytes'])
