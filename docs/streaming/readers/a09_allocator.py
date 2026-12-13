from pathlib import Path
import json,sys,hashlib,subprocess,os,time,shutil
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/a09-allocator-r1'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_A09_ALLOCATOR_2026_12_13.json'
sys.path.insert(0,str(r/'tools'))
from engine_build_provenance import source_snapshot
spec=read(contract)

if not __debug__:raise RuntimeError('assertions required')
from engine_build_provenance import validate_record
refs=[]
def checked(x):
 path=Path(x['path'])
 assert ref(path)==x,path
 refs.append(x)
 return read(path)
prior=checked(spec['prior'])
assert prior['head']==spec['head'] and prior['status']=='PASS_COMMITTED_A09_BOUND'
for historical in spec['history']:checked(historical)
source=source_snapshot(r)
proof=checked(ref(b/'release-provenance.json'))
validate_record(proof,source,r/'bin/Cubatarium.exe')
assert proof['git_sha']==spec['head']
assert proof['command']=='cmake --build build/desktop-msvc --config Release --target Cubatarium --parallel 8'.split()
old=read(Path(checked(prior['receipt'])['provenance']['path']))['source']
assert old['sha256']==spec['source']
change=[k for k in set(source['files'])|set(old['files']) if source['files'].get(k)!=old['files'].get(k)]
assert change==['src/Test/CatalogWorkerRetirementTest.cpp'] and old['files'][change[0]]==spec['before']['sha256']
data={}
times={}
for name,cmd in spec['commands'].items():
 q=checked(ref(b/(name+'.outcome.json')))
 assert q['source']==source['sha256'] and q['command']==cmd and q['exit_code']==0
 assert 0<q['seconds']<=spec['timeout_seconds'][name]
 assert q['log']==ref(b/(name+'.log'))
 refs.append(q['log'])
 times[name]=q['seconds']
 if name in ('desktop','units'):continue
 path=b/(name+'.json')
 assert str(path)==cmd[-1]
 report=checked(ref(path))
 assert report['status']==('PASS_SCOPED_N10_II_G05_G06_SOURCE_AND_OWNER_LIMITS' if name=='generation-scheduler-source' else 'PASS')
 data[name]=report
def yes(row,keys):
 for key in keys.split():assert row[key] is True,key

a,census,graph,workers,returned,retire=[data[k] for k in
 'allocator-owner owner-census owner-graph worker-threads returned-controls producer-retirement'.split()]
life=returned['generation_control_lifetime']
widths=life['widths']
assert len(widths)==12 and widths==workers['source_widths'] and widths[:7]==a['requests']
assert len(a['rows'])==7
for i,row in enumerate(a['rows']):
 yes(row,'exact final0 weak_retained')
 assert row['bytes']==widths[i]
yes(a,'query_allocates0 unknown_profile_external_overcoverage_overflow_controls')
yes(a['chain'],'exact final0 weak_graph released')
assert len(a['refusal_cases'])==5
for i,row in enumerate(a['refusal_cases']):
 assert row['prefix']==i
 yes(row,'clean retry_exact')
retry=data['control-refusal']['cases']
assert len(retry)==4
for i,row in enumerate(retry):
 yes(row,'same_request_queued exact_retry_committed')
 assert row['prefix']==i and not any(row[k] for k in ('rollback_new_attempts','retained_after_tick','work_after_idle','threw'))
def charge(blocks,covered,extra,base):
 assert len(blocks)==len(covered)==len(widths)
 assert all(0<=c<=n for n,c in zip(blocks,covered))
 assert sum(w*c for w,c in zip(widths,covered))==base
 assert sum(w*n for w,n in zip(widths,blocks))==extra+base
yes(census,'actual_requests_exact no_owner_count_changes source_final0_with_live_inspectors decoder_final0_with_live_inspectors incomplete_profile_unbound_job_controls')
charge(census['blocks'],census['covered'],census['additional_requests'],census['covered_requests'])
assert a['chain']['peak']==census['additional_requests']+census['covered_requests']
yes(graph,'active_worker_view_missing_rejected aliases64_deduplicated job_and_result_retired scratch_retired pooled_field_retired settings_owner_deduplicated')
assert graph['completed_covered']==widths[4]+widths[10]
assert graph['scratch_covered']==widths[4]+widths[6]
assert [row['mode'] for row in workers['cases']]==[0,1,2]
for row in workers['cases']:
 n=workers['workers']
 assert row['participant_count']==n+1 and row['global_work_slots_active']==n and row['global_work_slots_after']==0
 yes(row,'debt0 all_idle_scopes_restored closed_phase_rejected post_task_sources_clear missing_epoch_profile_domain_alias_controls outcomes_correct passive_query_ok')
 charge(row['active_blocks'],row['active_covered'],row['active_additional'],row['active_covered_requests'])
 assert row['active_covered_requests']==n*(widths[4]+widths[6])
 charge(row['idle_blocks'],[n if i==4 else 0 for i in range(12)],row['idle_additional'],row['idle_covered_requests'])
 charge(row['post_task_blocks'],[0]*12,row['post_task_additional'],row['post_task_covered_requests'])
 assert row['idle_decoder_request_base']==0 and row['active_decoder_request_base']>0
yes(returned,'ordinary_factory_observed measured_control_factory_retirement0 caller_aliases_and_foreign_counter_controls missing_late_reassigned_history_rejected missing_caller_rejected inspector_extends_no_source_lifetime last_result_releases_settings quota_and_result_credit0')
assert returned['measured_job_control_bytes']==widths[4] and returned['measured_guard_control_bytes']==widths[10]
assert returned['escaped_covered']==returned['weak_covered']==widths[4]+widths[10]
assert returned['after_weak_guard_control_requests']==widths[4]
assert returned['remaining_additional']==widths[0]+widths[2]+widths[8]
assert returned['escaped_additional']==returned['remaining_additional']+widths[7]+widths[9]
assert returned['remaining_covered']==returned['final_additional']==0
yes(life,'caller_omission_rejected tick_omission_rejected final_credits_zero')
assert life['calls']==9 and life['installed']==8
expected=[('idle',0,0),('queued',0,9),('full',8,1),('cancel_waiting_for_tick',8,1),
          ('deferred',6,1),('resumed',7,0),('retired',0,0)]
for row,(name,n,q) in zip(life['phases'],expected,strict=True):
 assert (row['phase'],row['retained'],row['queued'])==(name,n,q)
 charge(row['blocks'],row['excluded'],row['additional'],row['covered'])
 assert row['additional']==sum(widths[i] for i in [0,2,7,8])+(n+q)*widths[9]
 assert row['covered']==n*(widths[4]+widths[10])
yes(retire,'cohort_debt0 constructor_exact_retry exact_successor_committed scheduler_before_populator')
assert retire['max_visible_pairs']==1 and len(retire['cycles'])==8 and retire['constructor_refusal_prefixes']>=5
for row in retire['cycles']:
 yes(row,'all_payloads_retired cancellation_callback_valid')
 assert row['pair_destroyed']==1 and row['busy_retries']==64
resident=data['resident-generation-progress']
yes(resident,'exact_same_capacity_retry no_regeneration_while_blocked original_cold_successor owners_retired resident_progress')
assert resident['ready_buffer_heap_after_retirement']==0
buffer=data['generation-buffer-ownership']
assert buffer['overlap_live_budget_bytes']==buffer['scratch_requested_bytes']+buffer['overlap_ready_all_bytes']
assert buffer['retired_live_bytes']==0
scheduled=data['generation-scheduler-source']
assert not scheduled['failures'] and len(scheduled['checks'])==8 and not scheduled['released']['controls']
assert scheduled['released']['owners']['source_leased']==0
result=dict(lifetime=life,worker_modes=[x['mode'] for x in workers['cases']],cohort=workers['workers'],
            weak_remaining=returned['remaining_additional'],weak_final=returned['final_additional'],
            busy_retries=retire['busy_retries'],control_prefixes=len(retry),factory_prefixes=len(a['refusal_cases']),
            source=source['sha256'],times=times,executable=ref(r/'bin/Cubatarium.exe'))
v=dict(status='PASS_A09_ALLOCATOR',result=result,refs=refs)
out=b/'verification.json'
if out.exists():assert read(out)==v
else:save(out,v)
print(v['status'],len(data),life['installed'])
