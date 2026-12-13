from pathlib import Path
import json,sys,hashlib,subprocess,os,time,shutil
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/a03-names-r4'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_A03_NAMES_R4_2026_12_13.json'
sys.path.insert(0,str(r/'tools'))
from engine_build_provenance import source_snapshot
spec=read(contract)
if not __debug__:raise RuntimeError('requires assertions')
from engine_build_provenance import validate_record
from engine_smoke_run import world_fingerprint
def state():
 return dict(source=source_snapshot(r),config=ref(r/'bin/config.json'),source_world_sha256=world_fingerprint(r/spec['world']))
reg=dict(contract=ref(contract),**state())
assert reg['config']==spec['config'] and reg['source_world_sha256']==spec['source_world_sha256']
assert read(b/'registration.json')==reg
prior=Path(spec['prior']['path'])
assert ref(prior)==spec['prior'] and read(prior)['head']==spec['head']
assert read(prior)['status']=='PASS_COMMITTED_A03_INPUTS'
refs=[ref(b/'registration.json'),ref(b/'release-provenance.json')]
record=read(b/'release-provenance.json')
assert record==read(r/'build/desktop-msvc/release-provenance.json')
validate_record(record,reg['source'],r/'bin/Cubatarium.exe')
assert record['git_sha']==spec['head'] and record['command']==spec['expected'].split()
failed=spec['previous']
for expected in ['FAIL_PKG_CONFIG_PATH','FAIL_STALE_MSVC_PATH','FAIL_MISSING_MERGE_CONSTRUCTOR']:
 path=Path(failed['path'])
 assert ref(path)==failed
 old=read(path)
 assert old['status']==expected
 for record in [old['contract'],*old['records']]: assert ref(Path(record['path']))==record
 refs.append(failed)
 failed=old.get('previous')
assert failed is None
configuration=b/'configure.log'
assert 'Generating done' in configuration.read_text(errors='replace')
refs.append(ref(configuration))
times={}
reports={}
for name in spec['commands']:
 outcome=b/(name+'.outcome.json')
 q=read(outcome)
 assert q['command']==spec['commands'][name] and 0<q['seconds']<=spec['timeout_seconds'][name]
 for k in ['source','config','source_world_sha256']:assert q[k]==reg[k]
 if name=='desktop':assert q['exit_code']==0 and 'Release provenance:' in (b/'desktop.log').read_text(errors='replace')
 if name!='lease':assert q['exit_code']==0,name
 if name not in ('desktop','units','lease'):
  path=b/(name+'.json')
  refs.append(ref(path))
  j=read(path)
  if name in ('history','repeat2'):
   assert j['status']=='PASS_SCOPED_RT2_NINE_SELECTED_INPUTS' and not j['failures'] and not j['whole_domain_qualified']
   assert [i['id'] for i in j['cases'] if i['pass']]==['R23','R24','R25']
   assert len(j['missing_rows'])==18 and len(j['missing_families'])==9 and all(j['negative_binding'].values())
   assert j['resource_intervals']
   life=j['managed_lifetime']
   assert life['owners']==2 and life['payload']>0 and life['retired'] and life['parse_failure']
   h=j['live_history']
   assert h['status']=='PASS' and h['families']==511 and h['aliases']==2
   assert h['escaped']==h['callbacks']==1 and h['construction']==2
   assert h['live_text']>h['retired_text']>0 and h['image_decoder']>0 and h['managed_payload']>0
   assert not h['owner_rows'] and not h['whole_history']
   assert h['pinned'] and h['retired'] and h['overflow_refused']
   assert h['observer_bytes']==8 and h['scope_bytes']>0 and h['entry_bytes']>0
   z=j['worldgen_history']
   assert z['pairs']==2 and z['independent_retirement'] and z['overflow_refused']
   assert z['capacity']==8 and z['observer_bytes']==16 and z['inline_bytes']>0
   assert z['build_guard'] and z['build_bytes']>0 and z['weak_reserve']>0
   assert z['child_bytes']>0 and z['two_children']==2*z['child_bytes'] and z['retired_bytes']==0
   reports[name]=dict(h,versions=z,managed=life)
  elif name in ('typed1','typed2'):
   assert j['status']=='PASS_SCOPED_RT2_TYPED_RUNTIME_TEXT' and not j['failures']
   h=j['name_storage']
   assert h['retired'] and h['stale_rejected'] and h['initial']==h['end']
   assert sum(h['overlap'])-sum(h['initial'])==2*h['per_worker']>0
   assert all(x>y for x,y in zip(h['overlap'],h['initial']))
   reports[name]=h
  elif name=='settings':
   assert j['status']=='PASS_SCOPED_RT1_FIXED_CURRENT_TEXT_SOURCE' and not j['failures']
   reports[name]=j['status']
  elif name=='fullworld':
   assert j['status']=='PASS_SCOPED_WORLD_INPUTS_FULL28_SOURCE' and not j['failures'] and j['full28_pass']
   reports[name]=j['status']
  elif name=='names':
   assert j['status']=='PASS' and j['aggregate_retired'] and not j['thread_exit_live']
   assert j['ordinary_exact'] and j['ordinary_query_allocate0'] and j['refusal_preserves_state'] and j['refusal_prefixes']>=3
   reports[name]={k:j[k] for k in ('ordinary_steps','refusal_prefixes','observed_retained','thread_exit_live','aggregate_retired')}
  elif name=='callbacks':
   assert j['status']=='PASS' and j['slots']==35 and j['reference_owners_match']
   assert j['unknown_callback_not_invoked'] and j['query_allocate0'] and j['owner_references_unchanged']
   assert any(j['geometry_callbacks_present']) and j['geometry_weak_root_requests']>0
   reports[name]=j
  elif name in ('managed','dom','files','world'):
   verdict={'managed':'MANAGED_OWNER_RIGID_PATH_ONLY','dom':'MANAGED_DOM_PRODUCER_ONLY','files':'MANAGEDFILES_FAMILY','world':'WORLD_INPUTS_CPU27_PENDING_WORLD'}
   assert not j['failures'] and j['status']=='PASS_SCOPED_'+verdict[name]
   reports[name]=j['status']
  elif name=='features':
   assert j['status']=='PASS_SCOPED_FEATURES_REFS_INPUT_SOURCE_OTHERS_OPEN' and not j['failures']
   reports[name]=j['status']
  else:
   assert j['status']=='PASS' and not j['failed_cases']
   reports[name]=j['status']
 times[name]=q['seconds']
 refs.extend([ref(outcome),ref(b/(name+'.log'))])
assert reports['history']==reports['repeat2'] and reports['typed1']==reports['typed2']
root=b/'lease'
smoke=root/'smoke-verdict.json'
v=read(smoke)
assert (v['status'],q['exit_code']) in [('PASS',0),('UNTESTED',2)]
components=v['components']
for k in 'runtime startup observation normal_shutdown generation_shutdown build_provenance'.split():
 assert components[k]['status']=='PASS',k
assert components['runtime']['exit_code']==0 and components['build_provenance']['record_sha256']==refs[1]['sha256']
assert {k for k,x in components.items() if x['status']=='UNTESTED'} <= {'route','inspection','visual','fixture_opaque_depth','performance'}
assert all(x['status'] in ('PASS','UNTESTED') for x in components.values())
refs.extend(ref(x) for x in [smoke,root/'flight_sim_report.json'])
assert spec['env']=={'CUBA_CATALOG_ROOT_SOURCE':str(b/'roots')}
phases={}
for phase in ('menu','in-game'):
 path=b/'roots'/(phase+'.json')
 a=read(path)
 refs.append(ref(path))
 assert a['entrypoint']=='flight' and a['phase']==phase
 assert a['valid'] and a['stable'] and a['launcher'] and a['joined']
 assert a['worlds']==a['member_worlds']>0 and a['resources']==a['member_resources']>=6
 assert a['catalogs']>0 and not a['whole_supported']
 if phase=='in-game':assert a['active']==3 and a['workers']>0
 assert a['controls']==dict.fromkeys('builtin active_once missing_rejected wrong_rejected ambiguous_rejected mismatch_rejected retained_once released'.split(),True)
 t=a['threads']
 assert t['checks']==dict.fromkeys('nested worker overlap retired joined changed missing detached overflow uncovered partial'.split(),True)
 assert t['callers']==1 and t['workers']==a['workers']+t['extra'] and t['extra']>=0
 n=t['callers']+t['workers']
 assert t['readers']==7*n and t['pins']==4*n and t['names']==n
 assert t['copies']==4*a['worlds']+6*n+2*t['shared']+2*(3*t['coop']+t['locals'])
 assert len(t['weak_sizes'])==6 and min(t['weak_sizes'])>0 and t['weak_bytes']==n*sum(t['weak_sizes'])
 light=a['lighting']
 assert light['memos']==a['worlds']
 assert 0<=light['weak_entries']<=light['weak_limit']==2*light['fields']+1024*a['worlds']
 if phase=='in-game':assert light['fields']>0
 m=a['mesh']
 assert m['caches']==a['worlds']
 assert 0<=m['memo_proofs']<=m['memo_inputs']<=16384*m['caches']
 assert m['proofs']==m['memo_proofs']+m['published']+m['extra_proofs'] and m['extra_proofs']>=0
 if phase=='in-game':assert m['proof_revision']>0 and m['memo_proofs']>0 and m['published']>0
 s=a['saves']
 assert s['persistence']==a['worlds'] and s['receipt_limit']==256*a['worlds']
 assert 0<=s['sessions']<=a['worlds'] and s['slots']==257*a['worlds']+s['sessions']
 assert m['references']>=m['cache_leases']+m['backend_leases']
 assert m['captures']<=m['capture_max']==512*m['caches']
 assert m['awaiting']<=m['awaiting_max']==32*m['caches'] and m['awaiting_bytes']<=33554432*m['caches']
 assert m['pending']<=m['pending_max']==m['gpu_limit']//m['gpu_minimum']
 assert m['gpu_minimum']>0 and m['snapshot_limit'] and m['result_limit']
 expected=2*light['fields']+a['worlds']+m['geometry']+m['memo_inputs']+m['light']+m['proofs']+m['capture_max']
 expected+=2*(m['cache_leases']+m['backend_leases']+m['awaiting_max']+m['pending_max'])
 assert light['publication_slots']==expected
 z=a['worldgen_history']
 assert z['matched'] and all(z[k]==reports['history']['versions'][k] for k in ('capacity','observer_bytes','inline_bytes'))
 assert all(0<=z[k]<=z['capacity'] for k in ('old_packs','old_features','old_refs'))
 j=a['member_projection']
 assert j['reject_missing'] and j['reject_stale'] and not any(j[k] for k in ('whole','caller_known','source_known'))
 assert j['thread_count']==n and j['thread_epoch']>0 and j['load_epoch']>0
 assert j['thread_weak']==t['weak_bytes'] and j['text_copies']==t['copies']
 assert j['versions']==[1+z[k] for k in ('old_packs','old_features','old_refs')]
 assert all(j[k]==reports['history']['versions'][k] for k in ('build_bytes','weak_reserve'))
 assert j['pack_bytes']>0 and j['pair_bytes']>0 and j['detached_bytes']>=0
 rows=dict(G01=3,G02=a['resources'],G03=2*a['worlds'],G04=j['escaped_keys'],
           T01=4*t['shared'],T02=11*n,T03=0,T04=0,RQ01=4*(3*t['coop']+t['locals']),
           RQ02=2*j['mesh_completed'],RQ03=j['relight_completed'],
           R01=2*light['fields']+a['worlds'],R02=m['geometry']+m['memo_inputs']+m['light']+2*m['cache_leases'],
           R03=m['capture_max']+2*(m['awaiting_max']+m['pending_max']),
           R04=2*m['backend_leases'],R05=m['proofs'],R06=s['slots'],P01=0)
 assert list(rows)==[row['id'] for row in read(d/'S4_02_C06_FINAL_PROFILE_BINDINGS_CERTIFICATE_2026_11_26.json')['owner_rows']]
 assert list(rows.values())==j['slots'] and sum(j['slots'])==j['total']==j['owner_total']
 u=a['resource_projection']
 assert u['callbacks_known'] and u['closed_rejected'] and u['stale_rejected']
 assert u['callback_mask']==(1<<35)-1 and 0<u['present']<=u['cells']<=35
 assert u['callback_bytes']>=0 and u['registry_source_static']>0
 assert len(u['started'])==10 and 2*sum(u['started'])+1==j['load_epoch']
 assert all(x>0 for x in u['started'][3:9])
 assert u['shared_base'] and len(u['bytes'])==4 and u['supplied']==204
 assert [bool(u['supplied']&(1<<i)) for i in [2,3,6,7]]==[x>0 for x in u['bytes']]
 assert u['distinct']==(sum(u['bytes'])-u['bytes'][2] if u['bytes'][3] else 0)
 assert u['registry_bytes']>=0 and u['image_bytes']>=0
 cur=a['current_inputs']
 assert not cur['coverage'] and not cur['history'] and cur['world_revision']>0
 assert cur['mask']==511 and len(cur['bytes'])==9
 payloads=cur['bytes']
 assert payloads[:2]==[j['pack_bytes'],j['pair_bytes']] and payloads[2:4]+payloads[6:8]==u['bytes']
 assert payloads[5]==cur['document_payload']+cur['document_factories']
 assert cur['document_epoch']>0 and cur['document_static']>0
 assert u['started'][9]>0 and cur['document_epoch']==2*u['started'][9]+1 and not cur['documents'] and payloads[5]==0
 assert payloads[4]>0 and payloads[8]>0
 assert bool(cur['documents'])==bool(cur['document_factories'])
 names=a['name_storage']
 assert names['revision'] and names['stable'] and names['static_bytes']>0
 assert len(names['owners'])==len(names['bytes'])==2
 assert all(0<=x<=n and bool(x)==bool(y) for x,y in zip(names['owners'],names['bytes']))
 assert sum(names['bytes'])>=cur['name_text']
 assert payloads[8]==max(cur['settings_text'],sum(names['bytes']))
 assert names['default_limit']==16777216 and 0<=names['settings_reserved']<=names['settings_limit']
 if names['scheduler']:assert names['settings_limit']>=names['default_limit']
 else:assert not names['settings_limit'] and phase=='menu'
 assert cur['text_copies']==t['copies'] and cur['name_threads']==n
 phases[phase]=dict(a,member_terms=rows)
assert phases['in-game']['current_inputs']['world_revision']>phases['menu']['current_inputs']['world_revision']
assert phases['in-game']['current_inputs']['bytes'][4]>phases['menu']['current_inputs']['bytes'][4]
menu=phases['menu']['resource_projection']
game=phases['in-game']['resource_projection']
assert game['started'][3]>menu['started'][3] and game['started'][4:9]==menu['started'][4:9]
assert game['cells']==35 and game['present']>menu['present']
result=dict(names_exe=ref(r/spec["commands"]["names"][0]),world_exe=ref(r/spec["commands"]["typed1"][0]),callback_exe=ref(r/spec['commands']['callbacks'][0]),reports=reports,unit_exe=ref(r/spec['commands']['history'][0]),times=times,executable=ref(r/'bin/Cubatarium.exe'),source=reg['source']['sha256'],smoke=v['status'],untested=[k for k,x in components.items() if x['status']=='UNTESTED'],phases=phases)
v=dict(status='PASS_A03_NAMES',result=result,refs=refs)
out=b/'verification.json'
if out.exists():assert read(out)==v
else:save(out,v)
print(v['status'],times)
