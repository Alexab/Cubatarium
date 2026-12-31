from pathlib import Path
import json,sys,hashlib,subprocess,os,time,shutil
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/a09-storage-r1'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_A09_STORAGE_2026_12_13.json'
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
assert prior['head']==spec['head'] and prior['status']=='PASS_COMMITTED_A09_ALLOCATOR'
for historical in spec['history']:checked(historical)
source=source_snapshot(r)
proof=checked(ref(b/'release-provenance.json'))
validate_record(proof,source,r/'bin/Cubatarium.exe')
assert proof['git_sha']==spec['head']
assert proof['command']=='cmake --build build/desktop-msvc --config Release --target Cubatarium --parallel 8'.split()
old=read(Path(checked(prior['receipt'])['provenance']['path']))['source']
assert old['sha256']==spec['source']
change=[k for k in set(source['files'])|set(old['files']) if source['files'].get(k)!=old['files'].get(k)]
link=checked(ref(b/'link-addendum.json'))
assert checked(link['failure'])['exit_code']!=0 and 'LNK2019' in (b/'units.log').read_text(errors='replace')
before={Path(i['path']).relative_to(r).as_posix():i['sha256'] for i in [*spec['before'],link['before']]}
assert set(change)==set(before) and all(old['files'][k]==before[k] for k in change)
data={}
times={}
for name,cmd in spec['commands'].items():
 label='units-link' if name=='units' else name
 q=checked(ref(b/(label+'.outcome.json')))
 assert q['source']==source['sha256'] and q['command']==cmd and q['exit_code']==0
 assert 0<q['seconds']<=spec['timeout_seconds'][name]
 assert q['log']==ref(b/(label+'.log'))
 refs.append(q['log'])
 times[name]=q['seconds']
 if name in ('desktop','units'):continue
 path=b/(name+'.json')
 assert str(path)==cmd[-1]
 report=checked(ref(path))
 assert report['status']=='PASS'
 data[name]=report
def yes(row,keys):
 for key in keys.split():assert row[key] is True,key

p,n,e,normal,stress,returned=[data[k] for k in 'pipeline-storage name-storage engine-tls worker-threads worker-storage returned-controls'.split()]
yes(p,'fresh_query_no_world ordinary_queries_allocate0 history_callback_world_overflow_controls unmodeled_request_control')
assert p['persistent_refusal_prefixes']==110
assert {(z['descriptor'],z['image_mode']) for z in p['cases']}=={(i,j) for i in range(6) for j in range(2)}
assert len(p['cases'])==12
for case,obs in zip(p['cases'],p['ordinary_requests'],strict=True):
 assert (obs['descriptor'],obs['image_mode'])==(case['descriptor'],case['image_mode'])
 assert case['cold']==case['idle'] and obs['final_live']==obs['query_allocations']==0
 assert sum(case['cold'])==obs['retained'] and sum(case['active'])==obs['active']
 assert sum(case['spawn'])==obs['spawn'] and obs['peak']<=case['transition_upper']
yes(n,'aggregate_retired cached_value_constant fresh_no_backing history_overflow_controls ordinary_exact ordinary_query_allocate0 refusal_preserves_state source_registry_retired unmodeled_request_control')
yes(e,'borrowed_binding_roots clear_retains_capacity fresh_no_backing history_phase_alias_coverage_controls ordinary_query_allocate0 query_unchanged unmodeled_request_control')
assert n['thread_exit_live']==e['thread_exit_live']==0
assert e['ordinary_equality_checks']==e['checks']==8 and sum(e['final_requests'])==e['retained'][-1]
assert n['refusal_prefixes']==3 and e['ordinary_refusal_prefixes']==10
assert n['inline_bytes']==[24,32] and n['total_requests']==sum(n[k] for k in ('final_name_requests','final_merge_requests','final_vector_requests'))
w=stress['workers']
assert w==normal['workers']==stress['fresh_no_world_initialization_queries'] and 0<w<=4
assert stress['pipeline_storage_layout']==p['layout']==normal['pipeline_storage_layout']
assert stress['pipeline_holder_inline']==2080 and stress['ordinary_refusal_available']
assert stress['source_widths']==returned['generation_control_lifetime']['widths']
assert returned['generation_control_lifetime']['final_credits_zero']
assert len(normal['cases'])==len(stress['cases'])==3
def string_request(length):
 amount=(length|15)+1
 return 0 if amount<=16 else amount+(n['large_slack'] if amount>=n['large_threshold'] else 0)
summaries=[]
for i,(control,mode) in enumerate(zip(normal['cases'],stress['cases'],strict=True)):
 for sample in (control,mode):
  assert sample['mode']==i and sample['participant_count']==w+1
  yes(sample,'pipeline_storage_controls pipeline_allocator_coverage name_storage_controls engine_storage_controls all_idle_scopes_restored passive_query_ok outcomes_correct debt0 closed_phase_rejected post_task_sources_clear missing_epoch_profile_domain_alias_controls')
  assert sample['post_task_blocks'][0]==1+w and sample['post_task_covered_requests']==0
 assert control['pipeline_storage_requests']==mode['pipeline_storage_requests']
 assert control['post_task_additional']==mode['post_task_additional']
 rows=mode['storage_rows']
 assert len(rows)==w
 for row in rows:
  assert row['builds']==row['flags']==i+1 and row['replaced']==(i>0) and row['retired']
  assert row['merge']==string_request([8192,7,16000][i]) and row['publication']==string_request([8192,8192,16000][i])
  assert row['pipeline']==p['layout'][0]+sum(p['empty_world_requests'])
  assert row['engine']==row['publication']+2*e['widths'][0]+e['widths'][5]
  assert row['names']==row['merge']+sum(string_request(length) for length in [4079,4080,4096][:i+1])+n['entry_bytes']*(i+1)
 for key,field in [('pipeline','pipeline'),('names','name'),('engine','engine')]:
  assert sum(row[key] for row in rows)==mode[field+'_storage_additional']
 extra=sum(mode[k+'_storage_additional'] for k in ('pipeline','name','engine'))
 assert mode['pipeline_storage_additional']==sum(mode['pipeline_storage_requests'])
 summaries.append(dict(mode=i,per_worker=rows[0],workers=w,additional_storage=extra,
    prior_allocator_rows=mode['post_task_additional'],combined_named_heap=extra+mode['post_task_additional']))
ct=checked(ref(b/'ctest.outcome.json'))
assert ct['command']==link['ctest'].split() and ct['exit_code']==0 and ct['log']==ref(b/'ctest.log')
assert '100% tests passed' in (b/'ctest.log').read_text(errors='replace')
repeat=checked(ref(b/'ctest-report.json'))
assert repeat==stress
result=dict(phases=summaries,source=source['sha256'],times=times,executable=ref(r/'bin/Cubatarium.exe'),
             pipeline_variants=len(p['cases']),refusals=[p['persistent_refusal_prefixes'],n['refusal_prefixes'],e['ordinary_refusal_prefixes']],
             name_steps=n['ordinary_steps'],engine_checks=e['checks'],exit_live=[n['thread_exit_live'],e['thread_exit_live']])
v=dict(status='PASS_A09_STORAGE',result=result,refs=refs)
out=b/'verification.json'
if out.exists():assert read(out)==v
else:save(out,v)
print(v['status'],summaries)
