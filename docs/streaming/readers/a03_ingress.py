from pathlib import Path
import json,sys,hashlib,subprocess,os,time,shutil
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/a03-ingress-r2'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_A03_INGRESS_R2_2026_12_13.json'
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
assert read(prior)['status']=='PASS_COMMITTED_A03_CALLBACKS'
refs=[ref(b/'registration.json'),ref(b/'release-provenance.json')]
record=read(b/'release-provenance.json')
assert record==read(r/'build/desktop-msvc/release-provenance.json')
validate_record(record,reg['source'],r/'bin/Cubatarium.exe')
assert record['git_sha']==spec['head'] and record['command']==spec['expected'].split()
times={}
reports={}
for name in spec['commands']:
 outcome=b/(name+'.outcome.json')
 q=read(outcome)
 assert q['command']==spec['commands'][name] and 0<q['seconds']<=spec['timeout_seconds'][name]
 for k in ['source','config','source_world_sha256']:assert q[k]==reg[k]
 if name=='desktop':assert q['exit_code']==0 and 'Release provenance:' in (b/'desktop.log').read_text(errors='replace')
 if name not in ('lease','reapply'):assert q['exit_code']==0,name
 if name not in ('desktop','units','lease','reapply','text','cache','scratch','factory','move'):
  path=b/(name+'.json')
  refs.append(ref(path))
  j=read(path)
  reports[name]=j
 times[name]=q['seconds']
 refs.extend([ref(outcome),ref(b/(name+'.log'))])
dialogs=reports['dialogs']
assert dialogs==reports['again'] and dialogs['status']=='PASS' and dialogs['calls']==2
assert dialogs['load_callbacks']==3 and dialogs['rejections']==5 and dialogs['cancel']==2
assert dialogs['create_callbacks']==99 and dialogs['create_rejections']==4 and dialogs['advanced']
assert dialogs['selection'] and dialogs['passive']
assert [x['create'] for x in dialogs['cases']]==[False,True]
assert all(x['captured']>0 and x['delivered_once'] for x in dialogs['cases'])
j=reports['actions']
base,copied,grown=j['pack_call']
expected=[]
for n in [0,15,16,31,32,4079,4080,4095,4096,65536]:
 raw=0 if n<16 else (n|15)+1
 charge=4*(raw+39*(raw>=4096))
 expected.append([n,charge,charge,bool(charge)])
assert j['worker_text']==expected
checks={'text':['active settings text budget PASS','final_bytes=0'],'cache':['weak_catalog_payloads_retired=1 constructor_refusal_retry=1 final_credits=0'],'scratch':['refresh_name_refused=1 retained_text=0 credits=1','deep_terrain_quota_refused=1','population scratch success/quota/recovery/cancel PASS'],'factory':['actual_population_no_publication=1 unpinned_load_fallback=1 final=0'],'move':['factory context transfer PASS']}
for test,markers in checks.items():
 log=(b/(test+'.log')).read_text(errors='replace')
 for marker in markers:assert marker in log,(test,marker)
assert len(j['pack_world'])==4 and min(j['pack_world'])>0
assert 4096<base<copied<grown
assert j==reports['repeat'] and j['status']=='PASS' and j['nested']>j['outer']>0 and not j['query_attempts']
assert j['unknown_rejected'] and j['exception'] and j['successor'] and j['retired']
m=reports['members']
assert m['status']=='PASS' and m['slots']==35 and m['reference_owners_match'] and m['unknown_callback_not_invoked']
assert m['query_allocate0'] and m['owner_references_unchanged'] and not m['selected_final_live']
o=reports['operations']
assert o['status']=='PASS' and o['ordinary_equality_checks']>0 and o['refusal_prefixes']>0 and o['query_allocate0']
assert o['move_before_invoke_successor'] and not o['selected_final_live']
for key in 'gui_context world_progress main_menu hud console death_screen player_window worldgen_palette'.split():
 assert o[key+'_storage']['status']=='PASS'
assert all(o['hud_storage'][k]['callbacks']==80 for k in ('expanded','collapsed','quiet','rebuilt'))
assert o['player_window_storage']['opaque_action_rejected']
menu_test=o['main_menu_storage']
assert menu_test['widget_join'] and menu_test['listener_retired'] and menu_test['opaque_controls'] and not menu_test['unknown_invocations']
assert [c['dialog']['callbacks'] for c in menu_test['cases']]==[7,8]
assert all(not c['retired']['present'] for c in menu_test['cases'])
progress=o['world_progress_storage']
assert progress['widget_join'] and progress['opaque_and_tree_controls'] and progress['retired']
assert all(progress['save_folder_choice']['callback_present']) and all(progress['save_folder_choice']['callback_supported'])
genwidth=read(d/'S4_02_A03_GENDISPATCH_ACCEPTANCE_2026_12_13.json')['result']['inline_size']
width=read(d/'S4_02_A03_RELIGHTDISPATCH_ACCEPTANCE_2026_12_13.json')['result']['inline_size']
reports['running']=read(d/'S4_02_A03_MESHDISPATCH_ACCEPTANCE_2026_12_13.json')['result']['dispatch']
h=read(d/'S4_02_A03_PREFABS_ACCEPTANCE_2026_12_13.json')['result']['history']
baseline=read(d/'S4_02_A03_NAMES_ACCEPTANCE_2026_12_13.json')
reports['history']=baseline['result']['reports']['history']
root=b/'reapply'
smoke=root/'smoke-verdict.json'
v=read(smoke)
assert (v['status'],q['exit_code']) in [('PASS',0),('UNTESTED',2)]
components=v['components']
for k in 'runtime startup observation normal_shutdown generation_shutdown build_provenance'.split():
 assert components[k]['status']=='PASS',k
assert components['runtime']['exit_code']==0 and components['build_provenance']['record_sha256']==ref(b/'release-provenance.json')['sha256']
assert {k for k,x in components.items() if x['status']=='UNTESTED'} <= {'route','inspection','visual','fixture_opaque_depth','performance'}
assert all(x['status'] in ('PASS','UNTESTED') for x in components.values())
refs.extend(ref(x) for x in [smoke,root/'flight_sim_report.json'])
forced_status=v['status']
forced_untested=[k for k,x in components.items() if x['status']=='UNTESTED']
q=read(b/'lease.outcome.json')
root=b/'lease'
smoke=root/'smoke-verdict.json'
v=read(smoke)
assert (v['status'],q['exit_code']) in [('PASS',0),('UNTESTED',2)]
components=v['components']
for k in 'runtime startup observation normal_shutdown generation_shutdown build_provenance'.split():
 assert components[k]['status']=='PASS',k
assert components['runtime']['exit_code']==0 and components['build_provenance']['record_sha256']==ref(b/'release-provenance.json')['sha256']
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
 assert j['weak_reserve']==reports['history']['versions']['weak_reserve']
 # x64 MSVC static storage adds seven per-kind starts, five uint64s, thread id and four stack entries.
 assert j['build_bytes']==reports['families']['worldgen_history']['build_bytes']==reports['history']['versions']['build_bytes']+7*8+5*8+4+4*8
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
 actions=a['action_storage']
 if phase=='in-game':assert actions['runner']>0
 assert actions['depth']==actions['executing']==0 and 0<=actions['wrappers']<=u['callback_bytes']
 assert actions['additional']==actions['captured']+actions['runner']
 assert actions['joined']==u['callback_bytes']+actions['additional']
 cap=a['capture_dispatch']
 assert cap['workers'] in (0,1) and all(v>=0 for v in cap.values())
 if cap['workers']:
  assert cap['inline_size']==read(d/'S4_02_A03_CAPTURE_ACCEPTANCE_2026_12_13.json')['result']['inline_size'] and cap['active']<=1
  assert cap['packets']<=64 and 0<=cap['packets']-cap['ready']-cap['pending']<=cap['active']
 else:assert not any(cap.values())
 mesh=a['mesh_dispatch']
 assert 0<=mesh['active']<=mesh['workers']<=8 and all(v>=0 for v in mesh.values())
 assert mesh['pending']<=mesh['tasks']<=mesh['pending']+mesh['active']
 for key in ['task_bytes','snapshot_reservation']:assert mesh[key]==mesh['tasks']*reports['running'][0][key]
 if not mesh['workers']:assert not any(mesh.values())
 light=a['relight_dispatch']
 assert 0<=light['active']<=light['workers']<=4 and all(v>=0 for v in light.values())
 assert 0<=light['inputs']-light['world']-light['precaptured']<=light['active']
 if light['workers']:assert light['inline_size']==width
 else:assert not any(light.values())
 gen=a['generation_dispatch']
 assert 0<=gen['active']<=gen['workers']<=4 and 0<=gen['pending']<=gen['retained']<=8
 if gen['present']:assert gen['workers'] and gen['inline_size']==genwidth
 else:assert not any(gen.values())
 io=a['io_dispatch']
 assert 0<=io['active']<=io['workers']<=6 and io['callable_bytes']>=0 and io['queue_bytes']>=0
 loads,saves,receipts,flags,warmup,cleanup=io['pending']
 assert all(0<=n<=c<=limit for n,c,limit in zip((loads,saves+receipts+cleanup,flags,warmup),io['admitted'],[256,256,1,1]))
 assert bool(io['callable_bytes'])==bool(sum(io['pending']))
 if not io['workers']:assert not io['separate'] and not any(io['admitted']) and not io['queue_bytes']
 widgets=a['widget_callbacks']
 assert widgets['supported'] and widgets['context'] and widgets['checked']==127
 assert len(widgets['bytes'])==7 and sum(widgets['bytes'])==widgets['total']
 assert widgets['joined']==a['action_storage']['joined']+widgets['total']
 assert widgets['attached']==bool(widgets['present']&3)
 if phase=='menu':assert widgets['menu'] in (7,8) and widgets['present']&1
 if phase=='in-game':assert not widgets['attached'] and widgets['present']==124 and widgets['window']>0 and widgets['hud'] in (0,80)
 fresh=a['refresh']
 assert all(fresh[k] is True for k in ['invalid','busy','refused','before','added','retired','stale'])
 assert fresh['calls']==1 and fresh['payload']>0
 first,active,last=fresh['samples']
 assert first['build']+2==active['build']==last['build']
 assert first['revision']+1==active['revision']==last['revision']-1
 assert all(t['slots']==j['total'] and not t['history'] for t in fresh['samples'])
 assert all(first[k]==last[k]==0 for k in ['payload','factory','owners'])
 assert active['owners']==1 and active['payload']==fresh['payload'] and active['factory']>0
 cur=a['current_inputs']
 assert not cur['coverage'] and not cur['history'] and cur['world_revision']>0
 assert cur['mask']==511 and len(cur['bytes'])==9
 payloads=cur['bytes']
 old=a['retired_prefabs']
 assert old['revision'] and old['factory']==h['factory'] and old['capacity']==128
 assert old['weak_reserve']==old['capacity']*old['factory'] and old['inline_bytes']>0
 assert 0<=old['count']<=old['capacity'] and 0<=old['largest']<=old['total']<=old['count']*old['largest']
 defs=a['definition_storage']
 assert defs['revision'] and defs['count']>=1 and not defs['unknown'] and defs['static_bytes']>0
 assert 0<defs['current']<=u['bytes'][3] and defs['upper']==defs['current']+defs['other']
 assert bool(defs['other'])==(defs['count']>1)
 pub=a['publications']
 assert len(pub['count'])==len(pub['upper'])==len(pub['decoder'])==4 and min(pub['count'])>=1
 assert pub['cache_count']>=1 and pub['upper'][0]>=pub['cache_upper']>0 and pub['backing']>0
 assert sum(pub['count'])+pub['cache_count']<=a['resources']
 assert all(x>=y>0 and 0<=z<=x for x,y,z in zip(pub['upper'],u['bytes'],pub['decoder']))
 assert payloads[:2]==[j['pack_bytes'],j['pair_bytes']] and [payloads[2],payloads[6]]==[pub['upper'][0],pub['upper'][2]]
 assert payloads[7]==max(pub['upper'][3],defs['other'])
 assert payloads[3]==max(old['largest'],pub['upper'][1])
 assert payloads[5]==cur['document_payload']+cur['document_factories']
 assert cur['document_epoch']>0 and cur['document_static']>0
 # Each preceding refresh includes one busy-only Managed scope without a DOM
 # and one actual ReadStream whose document is retired before leaving the phase.
 assert first['build']==j['load_epoch']+2 and first['revision']==cur['document_epoch']
 busy_only=int(phase=='in-game')
 if busy_only:
  previous=phases['menu']
  assert u['started'][9]==previous['resource_projection']['started'][9]+2
  assert first['revision']==previous['refresh']['samples'][-1]['revision']
 assert u['started'][9]>0 and cur['document_epoch']==2*(u['started'][9]-busy_only)+1 and not cur['documents'] and payloads[5]==0
 assert payloads[4]>0 and payloads[8]>0
 assert bool(cur['documents'])==bool(cur['document_factories'])
 names=a['name_storage']
 assert names['revision'] and names['stable'] and names['static_bytes']>0
 assert len(names['owners'])==len(names['bytes'])==2
 assert all(0<=x<=n and bool(x)==bool(y) for x,y in zip(names['owners'],names['bytes']))
 assert sum(names['bytes'])>=cur['name_text']
 coop=a['cooperative_text']
 assert coop['revision'] and coop['stable'] and coop['static_bytes']>0
 assert 0<=coop['holders']<=3*t['coop'] and bool(coop['holders'])==bool(coop['bytes'])
 jt=a['job_text']
 assert jt['revision'] and jt['static_bytes']>0 and jt['tls_bytes']==8
 assert 0<=jt['threads']<=n and jt['threads']<=jt['copies']<=6*jt['threads']
 assert bool(jt['temporary'])==bool(jt['copies']) and bool(jt['scheduled'])==bool(jt['snapshots'])
 assert payloads[8]==max(cur['settings_text'],sum(names['bytes']),coop['bytes'],jt['temporary'],jt['scheduled'])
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
assert spec['reapply_env']=={'CUBA_CATALOG_ROOT_SOURCE':str(b/'forced'),'CUBA_PACK_REAPPLY':'1','CUBA_STARTUP_PROGRESS':'1'}
def trace(folder):
 path=b/folder/'pack-call.txt'
 refs.append(ref(path))
 rows=[list(map(int,line.split())) for line in path.read_text().splitlines()]
 for row in rows:
  assert len(row)==23 and min(row)>=0
  complete,peak,extra,n=row[:4]
  assert complete==1 and peak==max(row[7],row[15]) and peak>=extra>0 and n>0
  for offset in (4,12):
   core,borrowed,local,registry,total,alias,world,forwarded=row[offset:offset+8]
   assert core>0 and borrowed>0 and local>0 and not alias and world>0
   assert registry>=extra and total==core+borrowed+local+registry+world+forwarded
  assert row[4:7]==row[12:15] and row[10:12]==row[18:20]
 assert rows[0][20:]==[0,0,0] and rows[0][11]==0
 return rows
calls=trace('roots')
assert len(calls)==menu['started'][4]==game['started'][4]>0
forced=trace('forced')
for name in ['menu','in-game']:
 path=b/'forced'/(name+'.json')
 refs.append(ref(path))
 a=read(path)
 assert a['valid'] and a['joined'] and a['phase']==name
 assert a['resource_projection']['started'][4]==(len(calls) if name=='menu' else len(forced))
assert len(forced)>len(calls) and forced[-1][20:]==[0,0,1] and forced[-1][11]>0
for suffix in ('','2'):
 versions=reports['queued'+suffix]
 assert versions['status']=='PASS' and [versions[k] for k in ('packs','features','refs','completed')]==[2,3,3,4]
 assert versions['cancel_retired'] and versions['endpoint_controls'] and not versions['whole']
 small,large,last_ref,factory=versions['components']
 ptotal,ftotal,rtotal,controls=versions['totals']
 assert ptotal==versions['pack']+versions['after_pack']
 assert ftotal==versions['initial_pair']-small+versions['second_pair']-large+versions['after_pair']-last_ref
 assert rtotal==small+large+last_ref and 2*factory<controls<3*factory
 assert versions['cancel_delta']==[versions['after_pack'],versions['after_pair']-last_ref,last_ref,factory]
 assert versions['pair']==versions['expected']==versions['initial_pair']-small+large
 nine=reports['families'+suffix]
 assert nine['status']=='PASS_SCOPED_RT2_NINE_SELECTED_INPUTS' and not nine['failures'] and not nine['whole_domain_qualified']
 hist=nine['worldgen_history']
 assert hist['live_pack_bytes']==2*hist['remaining_pack_bytes']>0
 assert hist['pack_factories']==hist['factory_delta']>0 and hist['two_children']==2*hist['child_bytes']>0
 assert all(hist[k] for k in ('biomes_retired','build_guard','child_overflow','overflow_refused','independent_retirement'))
 old=reports['prefabs'+suffix]
 assert old['status']=='PASS' and old['overflow_rejected'] and not old['end'] and not old['query_attempts']
 assert old['before']==1+old['library_factory']+2*old['factory']+old['rebind']
 assert old['after']==1+old['library_factory']+2*old['factory']+old['escaped']
 assert old['combined']==old['reload']+old['rebind']
assert reports['queued']==reports['queued2'] and reports['prefabs']==reports['prefabs2']
assert reports['families']['worldgen_history']==reports['families2']['worldgen_history']
entries={}
charges={}
wrappers={}
regsize,tables,text,token,observed,cleared=reports['actions']['registry_maps']
assert min(regsize,tables,text,token)>0 and regsize+tables+text+token==observed>cleared>regsize+token
assert text>3*4096
def wrapper_sum(registry,storages,catalogs,caches,units,resources):
 merge,gpu,cache,storage,independent=units
 assert registry>=regsize+token and min(merge,gpu,cache,storage)>0 and independent==0
 assert 0<catalogs<=storages and 1<=caches<=2 and resources==5+storages+catalogs+caches
 return registry+merge+gpu+caches*cache+(storages-1)*storage+independent
for folder,pack_calls in [('roots',calls),('forced',forced)]:
 path=b/folder/'apply-entry.txt'
 refs.append(ref(path))
 rows=[list(map(int,line.split())) for line in path.read_text().splitlines()]
 assert len(rows)==2 and all(len(row)==51 and min(row)>=0 for row in rows)
 cold,live=rows
 assert cold[:3]==[1,0,1] and cold[3]>0
 assert cold[4]>0 and cold[5]==1 and cold[6]==sum(cold[10:28])>0
 assert cold[8:10]==[511,0] and cold[10]==3
 assert cold[37:40]==[8,1,1] and live[37:40]==[8,1,0]
 for entry in rows:
  assert entry[40]>=2 and entry[41]>0 and entry[42]>0 and min(entry[43:48])>0 and entry[50]>0
  assert entry[35]>=max(entry[41],entry[42])
 assert live[:3]==[3,int(folder=='roots'),1] and live[3]>cold[3]
 assert live[4]>0 and live[5]==1 and live[6]==sum(live[10:28])>0
 assert live[8:10]==[511,0] and live[10]==3
 assert all(live[28+i]>0 for i in [0,1,2,3,4,6,7])
 assert sum(not row[1] for row in rows)==len(pack_calls)
 for phase in ('menu','in-game'):
  snap=read(b/folder/(phase+'.json'))
  control=snap['job_text_control']
  assert control['changed'] and control['charge']==65536+16+39 and control['after']==control['before']>0
  assert control['active']==max(control['before'],control['charge'])
  packs=snap['action_packs']
  assert packs['covered'] and packs['revision'] and not packs['executing']
  assert len(packs['requests'])==3 and sum(packs['requests'])<=packs['callbacks']
  assert bool(packs['requests'][2])==packs['runner']
  if phase=='in-game':assert packs['runner']
  ws=snap['wrapper_sources']
  assert ws['revision'] and ws['registry']==regsize+ws['tables']+ws['text']+token and ws['token']==token
  assert ws['catalogs']==snap['catalogs'] and ws['caches']==snap['publications']['cache_count']
  assert ws['total']==wrapper_sum(ws['registry'],ws['storages'],ws['catalogs'],ws['caches'],ws['units'],snap['resources'])
  version_terms=snap['live_versions']
  member=snap['member_projection']
  retired=snap['retired_prefabs']
  assert version_terms['bodies'][0]>=member['pack_bytes'] and sum(version_terms['bodies'][1:])>=member['pair_bytes']
  assert version_terms['factories']>0 and version_terms['library_factory']==reports['prefabs']['library_factory']
  assert version_terms['detached'][0]==member['detached_bytes']
  first,active,last=snap['refresh']['samples']
  assert version_terms['total']==first['live']==last['live']==active['live']-active['payload']-active['factory']
  assert version_terms['total']==sum(version_terms['bodies']+version_terms['detached'])+version_terms['factories']+version_terms['library_factory']+retired['total']+(version_terms['definitions']+retired['count'])*retired['factory']
  assert snap['callback_controls']==[45,45,7,8,True]
  assert snap['row_controls']==[18,18,True]
  assert snap['apply_controls']==dict(dict.fromkeys(['members','nested','restored','busy','stale','current','released'],True),altered=30)
  if phase=='menu':assert live[3]>=snap['refresh']['samples'][-1]['build']
  else:assert snap['resource_projection']['started'][3]==len(rows)
 entries[folder]=rows
 path=b/folder/'apply-wrappers.txt'
 refs.append(ref(path))
 wrappers[folder]=[list(map(int,line.split())) for line in path.read_text().splitlines()]
 assert len(wrappers[folder])==len(rows)
 for w,entry in zip(wrappers[folder],rows):
  assert len(w)==11 and w[0]>0 and w[5:10]==ws['units']
  assert w[-1]==wrapper_sum(*w[1:5],w[5:10],entry[11])
 path=b/folder/'apply-live.txt'
 refs.append(ref(path))
 charges[folder]=[list(map(int,line.split())) for line in path.read_text().splitlines()]
 assert len(charges[folder])==len(rows)
 for charge,entry in zip(charges[folder],rows):
  assert len(charge)==16 and min(charge)>=0 and charge[0]==entry[1]
  assert charge[1]>=entry[28] and charge[2]+charge[3]>=entry[29] and charge[4]>0
  assert charge[10]==reports['prefabs']['factory'] and charge[14]==reports['prefabs']['library_factory']
  assert charge[15]==sum(charge[1:8])+sum(charge[8:10])*charge[10]+sum(charge[11:15])
primary=180*32+39+180*112
secondary=2*32+2*(4096+39)
owner=4096+39
assert reports['actions']['pack_aliases']==[7,5*(primary+secondary+owner)+secondary+owner]
assert reports['actions']['pack_join']==[grown+1491,grown+1571]
assert reports['actions']['parallel_text']==[2,7,416]
scheduler=reports['scheduler']
assert scheduler['status']=='PASS_SCOPED_N10_II_G05_G06_SOURCE_AND_OWNER_LIMITS' and not scheduler['failures']
assert all(scheduler['boundary_checks']) and all(c['passed'] for c in scheduler['checks'])
before,queued,cancelled,released,text_bytes=scheduler['job_text']
assert before==released and queued==cancelled==before+text_bytes and text_bytes>=2*(4096+16+39)
whole_test=reports['whole']
assert whole_test['status']=='PASS_WHOLE_OPERATION_PAYLOAD_SOURCE' and not whole_test['failures']
assert whole_test['actual_callback_calls']==4 and whole_test['callback_semantics']
assert [x['slot'] for x in whole_test['refusals']]==[0,6,7,13,23,25,28]
assert all(x['retry'] and x['passed'] and x['unknown'] and x['refusal_requests']==1 for x in whole_test['refusals'])
assert whole_test['no_early_whole'] and whole_test['scenes']
draws={}
joins={}
for folder,pack_calls in [('roots',calls),('forced',forced)]:
 path=b/folder/'pack-join.txt'
 refs.append(ref(path))
 rows=[list(map(int,line.split())) for line in path.read_text().splitlines()]
 full=[row for row in entries[folder] if not row[1]]
 assert len(rows)==len(pack_calls)==len(full)
 path=b/folder/'pack-progress.txt'
 refs.append(ref(path))
 draws[folder]=[list(map(int,line.split())) for line in path.read_text().splitlines()]
 assert len(draws[folder])==len(full)
 for row,call,entry,progress_row,extra in zip(rows,pack_calls,full,draws[folder],[c[-1]+w[-1] for c,w in zip(charges[folder],wrappers[folder]) if not c[0]]):
  epoch,end_epoch,charge,after,start,finish,present,final=progress_row
  assert epoch==end_epoch>0 and charge==after
  if folder=='forced' and entry[0]==1:
   assert 65<=charge<=128 and finish>=start+4 and start>=present>=1 and finish>=final>present
  else:
   assert not any(progress_row[2:])
   if folder=='forced':assert epoch>draws[folder][0][0]
  ready,returned,coverage,whole,prefix,caller,library,cpu,gpu,shared,other,callbacks,total=row
  assert min(row)>=0 and ready==returned==shared==1 and coverage==255
  assert whole>=prefix>=call[1]>0 and caller==call[8]-call[7]==call[16]-call[15]
  assert other==entry[42] and callbacks==entry[7] and gpu>=entry[41]
  assert total==extra+charge+whole+caller+library+gpu+other+callbacks
  if entry[0]==3:assert library>0 and cpu>0 and callbacks>0
 joins[folder]=rows
assert joins['roots'][0][:-1]==joins['forced'][0][:-1]
assert joins['forced'][0][-1]-joins['roots'][0][-1]==draws['forced'][0][2]
# Crosswalk only. A matching receipt authenticates prior scope, not current
# source compatibility or full admission.
cards=read(d/'ENGINE_REMEDIATION_REMAINING_PLAN_2026_12_03.json')['steps'][2]
order=[item['id'] for item in read(d/'S4_02_C06_FINAL_PROFILE_BINDINGS_CERTIFICATE_2026_11_26.json')['owner_rows']]
links={
 'G01':'history handoff version queued child liveversions',
 'G02':'registryowners root resource publication definition prefab liveversions bootentry',
 'G03':'root input jobtext',
 'G04':'escaped root biome handoff liveversions',
 'T01':'worker generation_dispatch mesh_dispatch relight_dispatch jobtext',
 'T02':'thread name queued definition prefab',
 'T03':'thread credit worktext jobtext',
 'T04':'thread worker',
 'RQ01':'worker coop queued jobtext',
 'RQ02':'worker mesh_dispatch mesh',
 'RQ03':'worker relight_dispatch field',
 'R01':'field definition',
 'R02':'mesh definition',
 'R03':'mesh capture mesh_dispatch',
 'R04':'mesh publication',
 'R05':'proof mesh',
 'R06':'save io_dispatch',
 'P01':'callbacks rowdomain construct joint action widget dialog refresh loadui createui packcall packworld applyentry bootentry rebuildjoin startupdraw actionpacks liveversions'
}
assert list(links)==order==cards['case_ids']
prior_sources={}
row_inputs={}
for idx,row_id in enumerate(order):
 keys=links[row_id].split()
 for key in keys:
  if key in prior_sources:continue
  info=cards[key+'_sources']
  receipt=Path(info['receipt']['path'])
  proof=info['required_postcommit_witness']
  witness=Path(proof['path'])
  observed=read(witness)
  assert observed['status']==proof['status'] and ref(receipt)==info['receipt']==observed['receipt']
  assert info['status']==read(receipt)['status'] and info['status'].startswith('PASS')
  prior_sources[key]=dict(receipt=ref(receipt),proof=ref(witness),head=observed['head'])
 row_inputs[row_id]=dict(prior=keys,slots={folder:[entry[10+idx] for entry in rows] for folder,rows in entries.items()},
    current_scope='member terms only' if row_id!='P01' else 'idle member value only, external and construction reconciliation pending')
assert len(prior_sources)==48
construction={}
assert reports['actions']['construction']==reports['repeat']['construction']==8
for folder,starts in entries.items():
 path=b/folder/'construction.txt'
 refs.append(ref(path))
 rows=[list(map(int,l.split())) for l in path.read_text().splitlines()]
 assert len(rows)==len(starts)==2
 for row,entry in zip(rows,starts):
  rev,merged,windows,loads,binds,textures,valid,success,idle,packs,models,*tail=row
  assert len(tail)==13 and tail[-3]==2*sum(tail[:-3])
  assert tail[-2]==(2 if entry is starts[0] else 0)
  assert (2<=tail[-1]<=9 if entry is starts[0] else tail[-1]==0)
  assert tail[:-3]==[packs,0,0,1,merged,loads,binds,textures,textures,models]
  assert packs==int(entry is starts[0]) and (models>0 if merged else models==0)
  assert rev==entry[3] and merged==1-entry[1] and windows==4*merged
  assert loads==binds==int(bool(entry[5]) and merged)
  assert (textures in [1,2] if merged else textures==0)
  assert valid==success==idle==1
 construction[folder]=rows
external={}
assert reports['families']['worldgen_history']['registry_aliases']==[1,1,8]
for folder,starts in entries.items():
 path=b/folder/'external.txt'
 refs.append(ref(path))
 rows=[list(map(int,l.split())) for l in path.read_text().splitlines()]
 assert len(rows)==len(starts)==2
 for row,entry,charge in zip(rows,starts,charges[folder]):
  revision,packs,features,refs_count,regs,images,diagnostics,documents,retired,parent,detached,total=row
  assert revision==entry[3] and 1<=packs<=9 and 1<=features<=9 and 1<=refs_count<=9
  assert 0<=parent==entry[13]<packs and 0<=detached<=regs<=9-packs
  assert 0<=images<=9-packs and 0<=diagnostics<=9-features
  assert bool(regs)==bool(charge[6]) and bool(images)==bool(charge[7]) and bool(diagnostics)==bool(charge[5])
  assert bool(documents)==bool(charge[13]) and retired==charge[9] and total==charge[-1]>0
 external[folder]=rows
producer={k:reports[k] for k in ('domain','cooperative','retirement')}
assert all(j['status']=='PASS' for j in producer.values())
domain,cooperative,retire=producer.values()
assert domain['alias64_deduplicated'] and domain['unknown_owner_rejected'] and domain['registry_final_payloads']==0
assert domain['actual_pools']==2 and domain['actual_workers']==4 and domain['calling_and_pool_thread_upper']==5
assert cooperative['queued_requests']==cooperative['completed_results']==cooperative['unrelated_global_slots_held']==8
assert cooperative['workers']==cooperative['content_roots_per_request']==4
assert cooperative['queued_text']==cooperative['cancel_text']>0 and not any(cooperative[k] for k in ('final_text','completed_catalog_payloads','cancelled_payloads'))
assert retire['constructor_refusal_prefixes']>=5 and retire['constructor_exact_retry']
assert retire['exact_successor_committed'] and retire['cohort_debt0'] and retire['scheduler_before_populator']
assert len(retire['cycles'])==8 and sum(j['busy_retries'] for j in retire['cycles'])==retire['busy_retries']==512
assert all(j['pair_destroyed']==1 and j['all_payloads_retired'] and j['cancellation_callback_valid'] for j in retire['cycles'])
for snap in phases.values():assert snap['row_controls']==[18,18,True]
producer_rows={}
for folder,starts in entries.items():
 path=b/folder/'owner-domain.txt'
 refs.append(ref(path))
 rows=[list(map(int,l.split())) for l in path.read_text().splitlines()]
 assert len(rows)==len(starts)==2
 for row,entry in zip(rows,starts):
  rev,current,gen,mesh,capture,relight,io,coop,pools,building,callers,weak,names,copies,shared,locals_n,mcap,rcap,saves,sessions,total=row
  assert current==1 and rev==entry[3] and total==entry[6]==sum(entry[10:28])
  assert all(0<=n<=cap for n,cap in zip(row[2:8],[4,8,1,4,6,4])) and pools==sum(row[2:8])
  assert callers>0 and names==callers+building+pools and weak>0
  assert copies==4*entry[5]+6*names+2*shared+2*(3*coop+locals_n)+entry[13]+entry[27]
  assert entry[14:21]==[4*shared,11*names,0,0,4*(3*coop+locals_n),2*mcap,rcap]
  assert (not mesh or mcap>0) and (not relight or rcap>0)
  assert entry[26]==saves+entry[5]+sessions and entry[27]==0
 producer_rows[folder]=rows
owned=reports['worldowned']
assert owned['status']=='PASS' and owned['selected_final_live']==0
assert all(owned[k] for k in ('ordinary_query_allocate0','raw_owner_callbacks_only','context_and_unknown_callback_controls','identity_domain_coverage_controls'))
assert owned['ordinary_equality_checks']>0 and owned['ordinary_refusal_prefixes']==sum(j['construction_attempts'] for j in owned['ordinary_observations'])>0
assert len(owned['ordinary_lighting_requests'])==3 and min(owned['ordinary_lighting_requests'])>0
callback_rows={}
for folder,starts in entries.items():
 path=b/folder/'callback-owners.txt'
 refs.append(ref(path))
 rows=[list(map(int,l.split())) for l in path.read_text().splitlines()]
 assert len(rows)==len(starts)==2
 for row,entry in zip(rows,starts):
  rev,current,cells,members,generator,world,mask,ui,wrappers_charge,captured,runner,executing,additional,total=row
  assert current==1 and rev==entry[3] and cells==45 and mask==127
  assert captured+runner+executing==additional and wrappers_charge<=members
  assert members+generator+world+ui+additional==total==entry[7]
 callback_rows[folder]=rows
ingress={}
control=reports['families']['candidate_ingress']
assert control==reports['families2']['candidate_ingress']
assert control['depth']==4 and control['definitions']>=control['replace']>=1 and control['files']>=1 and control['cpu_rows']>=2
assert all(control[k] for k in ('overlap_rejected','stale_rejected','retry_idle'))
for folder,starts in entries.items():
 path=b/folder/'ingress.txt'
 refs.append(ref(path))
 rows=[list(map(int,l.split())) for l in path.read_text().splitlines()]
 assert len(rows)==len(starts)==2
 for row,entry,window in zip(rows,starts,construction[folder]):
  rev,pre,begin,end,post,depth,conflict,valid,idle,defs,replacement,cpu,items,cubes,files,overlay=row
  assert rev==entry[3] and 0<pre==begin<=end==post and end-begin==2*sum(row[9:])
  assert depth==conflict==0 and valid==idle==1
  assert cpu==window[5] and defs==replacement==1+window[1]+cpu and cubes==0
  if entry[1]:assert not any((cpu,items,files,overlay))
  else:assert files>0 and items>=cpu>0
 ingress[folder]=rows
previous=Path(spec['previous']['path'])
assert ref(previous)==spec['previous']
failure=read(previous)
assert failure['status']=='FAIL_EXTRA_COLD_DEFINITION_BEFORE_REINDEX'
prior_rows={}
for folder,starts in entries.items():
 old=previous.parent/folder/'apply-entry.txt'
 assert ref(old) in failure['records']
 rows=[list(map(int,l.split())) for l in old.read_text().splitlines()]
 assert starts[0][40:43]==rows[0][40:43] and starts[0][41]==starts[0][42]>0
 assert starts[1][40]+1==rows[1][40] and starts[1][41]==rows[1][41]
 assert starts[1][42]+starts[0][42]==rows[1][42]
 prior_rows[folder]=rows
result=dict(previous=spec['previous'],prior_rows=prior_rows,ingress=ingress,candidate_controls=control,callback_rows=callback_rows,worldowned=owned,callback_controls={k:x['callback_controls'] for k,x in phases.items()},producer=producer,producer_rows=producer_rows,row_controls={k:x['row_controls'] for k,x in phases.items()},external=external,construction=construction,prior_sources=prior_sources,row_inputs=row_inputs,wrappers=wrappers,registry_maps=reports['actions']['registry_maps'],charges=charges,queued=reports['queued'],prefabs=reports['prefabs'],versions=reports['families']['worldgen_history'],pack_aliases=reports['actions']['pack_aliases'],pack_sources={key:x['action_packs'] for key,x in phases.items()},scheduler=ref(b/'scheduler.json'),scheduler_text=scheduler['job_text'],parallel_text=reports['actions']['parallel_text'],progress_draws=draws,whole_test=ref(b/'whole.json'),joins=joins,entries=entries,worker_text=expected,checks=checks,forced=forced,forced_status=forced_status,forced_untested=forced_untested,world_allocations=reports['actions']['pack_world'],pack_calls=calls,allocation_checks=reports['actions']['pack_call'],refresh={k:x['refresh'] for k,x in phases.items()},dialogs=dialogs,menu=[c['dialog']['callbacks'] for c in menu_test['cases']],progress=progress['save_folder_choice']['callback_present'],native={k:x['widget_callbacks'] for k,x in phases.items()},unit=ref(r/spec['commands']['operations'][0]),times=times,executable=ref(r/'bin/Cubatarium.exe'),source=reg['source']['sha256'],smoke=v['status'],untested=[k for k,x in components.items() if x['status']=='UNTESTED'])
v=dict(status='PASS_A03_INGRESS',result=result,refs=refs)
out=b/'verification.json'
if out.exists():assert read(out)==v
else:save(out,v)
print(v['status'],times)
