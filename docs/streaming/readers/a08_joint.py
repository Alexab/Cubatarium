from pathlib import Path
import json,sys,hashlib,subprocess,os,time,shutil
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/a08-joint-r2'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_A08_JOINT_R2_2026_12_13.json'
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
assert read(prior)['status']=='PASS_COMMITTED_A08_NATIVE'
assert ref(Path(read(prior)['receipt']['path']))==read(prior)['receipt']
for item in [spec['previous']['contract'],*spec['previous']['artifacts']]:assert ref(Path(item['path']))==item
refs=[ref(b/'registration.json'),ref(b/'release-provenance.json')]
record=read(b/'release-provenance.json')
assert record==read(r/'build/desktop-msvc/release-provenance.json')
validate_record(record,reg['source'],r/'bin/Cubatarium.exe')
assert record['git_sha']==spec['head'] and record['command']==spec['expected'].split()
times={}
for name in ['desktop','lease']:
 outcome=b/(name+'.outcome.json')
 q=read(outcome)
 assert q['command']==spec['commands'][name] and 0<q['seconds']<=spec['timeout_seconds'][name]
 for k in ['source','config','source_world_sha256']:assert q[k]==reg[k]
 if name=='desktop':assert q['exit_code']==0 and 'Release provenance:' in (b/'desktop.log').read_text(errors='replace')
 times[name]=q['seconds']
 refs.extend([ref(outcome),ref(b/(name+'.log'))])
root=b/'lease'
smoke=root/'smoke-verdict.json'
v=read(smoke)
assert (v['status'],q['exit_code']) in [('PASS',0),('UNTESTED',2)]
components=v['components']
for k in 'runtime startup observation normal_shutdown generation_shutdown build_provenance terrain_save_failure save_error_ui'.split():
 assert components[k]['status']=='PASS',k
assert components['runtime']['exit_code']==0 and components['build_provenance']['record_sha256']==refs[1]['sha256']
assert all(x['status'] in ('PASS','UNTESTED') for x in components.values())
report=root/'terrain-save-probe/report.json'
a=read(report)
assert a['status']=='PASS' and a['variant']=='flat_publication' and not a['flow_only'] and not a['face_repair_only']
refs.extend(ref(x) for x in [smoke,report,root/'flight_sim_report.json'])
assert a['seal_sync_ingress']==dict(mixed_count=1,sync_count=1,sync_deduped=True,shared_async_owner=True)
maps=a['terrain_arrival_fluid_maps']
assert [m['path'] for m in maps]==[0,1,2] and all(m['actual_surface_current'] and m['invalidated_before_publication'] for m in maps)
assert a['seed_seal_lifetime']==[dict(accepted=True,retained=not x,retired=x,world_replace=x) for x in [False,True]]
assert a['seed_seal_unload']==[dict(accepted=True,kept_exact=True,old_resident=True,veto=True),dict(accepted=True,kept_exact=True,old_resident=False,veto=False,fresh_reissue=True)]
drains=[]
for key,replace in [('seed_seal_streaming_drain',False),('seed_seal_replace_drain',True)]:
 row=a[key]
 assert row['world_replace']==replace and row['ticks']>0
 assert all(row[k] for k in 'terminal fresh_incarnation old_world_absent seed_seen actual_seal_mutation save_owner light_owner map_invalidated current_map'.split())
 assert row['seed_pending']==row['shore_pending']==0
 drains.append(row['ticks'])
for key,fields in [('queue','current_successor deduped missing_peer_retained'),('retirement','current_reissue fresh_incarnation removed_owner_retired'),('world_replacement','current_successor epoch_changed fresh_incarnation old_owners_retired'),('overlay','actual_overlay_published current_successor dependency_transferred missing_peer_retained same_state_refused')]:
 assert all(a['face_repair_'+key][k] for k in fields.split())
transitions=a['face_repair_transitions']
assert len(transitions)==3
for t in transitions:
 assert t['current_successor'] and t['dependency_transferred'] and t['frames'][-1]['publications']>t['before_publications']
 assert t['repair_pending']==t['target_mask']==0
seed=a['seed_arrival_bands']
assert seed['actual_seed_completed'] and seed['signed_sections'] and seed['shore_coalesced'] and seed['section_depths']==[6,12]
f=a['disk_fluid_seed_budget']
assert f['accepted'] and f['held_while_full'] and f['seed_retired'] and f['reached']==f['receivers']>0 and f['peak_depth']==f['queue_cap']
assert a['fluid_seed_competing_sections']['all_progress_before_near_completion']
assert not a['fluid_seed_fixed_order_control']['all_progress_before_near_completion']
result=dict(times=times,executable=ref(r/'bin/Cubatarium.exe'),source=reg['source']['sha256'],smoke=v['status'],untested=[k for k,x in components.items() if x['status']=='UNTESTED'],drain_ticks=drains,face_successors=len(transitions),seed=seed,pressure=f,expected_fixed_order_control=False)
joint=a['joint_terrain_pressure']
assert joint['active']==joint['queued_after']==1024 and joint['queued']==1023 and joint['ready']==1
assert all(joint[k] is True for k in ['refused','paused','installed','readmitted','resumed','retired'])
assert 3<=joint['seed_after']<=6 and 3<=joint['shore_after']<=7 and joint['face_after']==1
result['joint']=joint
v=dict(status='PASS_A08_JOINT',result=result,refs=refs)
out=b/'verification.json'
if out.exists():assert read(out)==v
else:save(out,v)
print(v['status'],result)
