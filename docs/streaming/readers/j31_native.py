from pathlib import Path
import json,sys,hashlib,subprocess,os,time,shutil
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/j31-native-r1'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_J31_NATIVE_2026_12_12.json'
if not __debug__:raise RuntimeError('requires assertions')
sys.path.insert(0,str(r/'tools'))
from engine_build_provenance import source_snapshot,validate_record
from engine_smoke_run import world_fingerprint
spec=read(contract)
snapshot=source_snapshot(r)
assert read(b/'registration.json')==dict(contract=ref(contract),source=snapshot)
refs=[ref(b/'registration.json'),ref(b/'release-provenance.json')]
def checked(item):
 path=Path(item['path'])
 assert ref(path)==item
 refs.append(item)
 return read(path)
w=checked(spec['prior'])
assert w['status']=='PASS_COMMITTED_J30_DESKTOP' and w['head']==spec['head']
previous=checked(w['verification'])['result']
assert previous['source']==snapshot['sha256'] and previous['executable']==ref(r/'bin/Cubatarium.exe')
record=read(b/'release-provenance.json')
assert record==read(r/'build/desktop-msvc/release-provenance.json')
validate_record(record,snapshot,r/'bin/Cubatarium.exe')
p=checked(spec['pressure'])
assert p['status']=='PASS_J27_PRESSURE'
for item in p['artifacts']:assert ref(Path(item['path']))==item
assert p['result']==dict(pressure_keys=257,turns=20,builds=257,dirty=0,original_edges=2,explicit_retirement=255,coalescing=5,admission=3,retry_raa=4,same_key=4)
assert ref(r/'bin/config.json')==spec['config'] and world_fingerprint(r/spec['world'])==spec['source_world_sha256']
reports={}
runs={}
for name in ['signed','lease']:
 root=b/name
 outcome=b/(name+'.outcome.json')
 q=read(outcome)
 cmd=q['command']
 assert cmd==spec['commands'][name] and cmd[cmd.index('--artifacts')+1]==str(root)
 assert ('--flow-only' in cmd)==(name=='signed') and '--flat-publication' in cmd
 assert 0<q['seconds']<=spec['timeout_seconds'] and q['source']==snapshot['sha256']
 for k in ('config','source_world_sha256'):assert q[k]==spec[k]
 smoke=root/'smoke-verdict.json'
 v=read(smoke)
 assert (v['status'],q['exit_code']) in [('PASS',0),('UNTESTED',2)]
 components=v['components']
 for k in 'runtime startup observation normal_shutdown generation_shutdown build_provenance terrain_save_failure save_error_ui'.split():
  assert components[k]['status']=='PASS',k
 assert components['runtime']['exit_code']==0 and components['build_provenance']['record_sha256']==refs[1]['sha256']
 assert all(x['status'] in ('PASS','UNTESTED') for x in components.values())
 report=root/'terrain-save-probe/report.json'
 a=reports[name]=read(report)
 assert a['status']=='PASS' and a['flow_only']==(name=='signed')
 refs.extend(ref(x) for x in [outcome,b/(name+'.log'),smoke,report,root/'flight_sim_report.json'])
 runs[name]=dict(seconds=q['seconds'],smoke=v['status'],untested=[k for k,x in components.items() if x['status']=='UNTESTED'])
a=reports['signed']
assert a['flow_capacity']==dict(actual_current_successor=True,automatic_readmission=True,limit=1024,refused_intent_retained=True)
assert a['flow_signed_publication']==[dict(mode=i,round=j,both_current=True,both_dirty=True,dispatched=1,merged=True) for i in range(3) for j in range(2)]
assert a['flow_forget']==[dict(mode=i,cooldown_released=True,forgotten=True,isolated=True,repeat_noop=True) for i in range(3)]
assert a['flow_world_lifecycle']['current_successor'] and all(a['flow_world_lifecycle'].values())
z=reports['lease']
assert z['mesh_protected_cancel']==dict(completed=1,outside_active=False,outside_cpu=False,outside_dirty=True,outside_successor_published=True,protected_active=True,protected_cpu=True,protected_dirty=False,protected_published_without_reschedule=True)
assert z['mesh_completed_cancel']==dict(actual_successor_published=True,completed_before_cancel=True,current=False,dirty=True,inflight=False,retained_draw=True,same_requested_revision=True)
assert z['mesh_completed_overflow']==dict(actual_successor_published=True,completed=1,dirty=True,dropped=1,orphan_inflight=False)
s=z['mesh_overflow_successor']
assert s['inputs_current'] and s['section_current'] and not s['dirty'] and s['publications_after']>s['publications_before']
assert z['mesh_world_replacement']==[dict(current=True,gpu=g,old_accepted=True,retired=True) for g in [False,True]]
for key in ['flow_admission_refusal','flow_seam_noop']:
 s=z[key]
 assert s['dispatched']==1 and not s['dirty'] and s['inflight_job']==s['pending_token']==0 and s['stage']==6
assert z['flow_unpublished_demand']['debt_retained'] and z['flow_unpublished_demand']['successor_queued']
status='PASS_J31_NATIVE'
v=dict(status=status,source=snapshot['sha256'],contract=ref(contract),references=refs,result=dict(runs=runs,capacity=a['flow_capacity'],signed_pairs=6,reentry_modes=3,lease=z['mesh_protected_cancel'],retained=p['result']))
out=b/'verification.json'
if out.exists():assert read(out)==v
else:save(out,v)
print(status,runs)
