from pathlib import Path
import json,sys,hashlib,subprocess,os,time,shutil
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/j28-lifecycle-r1'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_J28_LIFECYCLE_2026_12_12.json'
if not __debug__: raise RuntimeError('validation requires assertions')
sys.path.insert(0,str(r/'tools'))
from engine_build_provenance import source_snapshot
spec=read(contract)
reg=read(b/'registration.json')
assert reg['contract']==ref(contract) and reg['source']==source_snapshot(r)
previous=Path(spec['prior']['path'])
assert ref(previous)==spec['prior'] and read(previous)['head']==spec['head']
assert read(previous)['status']=='PASS_COMMITTED_J27_PRESSURE'
assert read(previous)['verification']==ref(previous.parent/'verification.json')
assert read(previous.parent/'verification.json')['result']['pressure_keys']==257
artifacts=[ref(b/'registration.json'),ref(b/'decor_mesh_integration_test.exe')]
assert artifacts[-1]['sha256']==ref(r/'build/desktop-msvc/Release/decor_mesh_integration_test.exe')['sha256']
for earlier in spec.get('failure',[]):assert ref(Path(earlier['path']))==earlier
for name,cmd,timeout in zip(spec['steps'],spec['commands'],spec['timeout_seconds'],strict=True):
    path=b/(name+'.outcome.json')
    x=read(path)
    assert x['command']==cmd.split() and x['exit_code']==0 and 0<x['seconds']<=timeout
    artifacts.extend([ref(path),ref(b/(name+'.log'))])
assert set(spec['parents'])=={'Q02-R1','Q02-C1','Q02-C2'}
for label,item in spec['parents'].items():
    path=Path(item['path'])
    assert ref(path)==item
    prior=read(path)
    assert prior['status']=='SCOPED_PASS_PACKAGE_OPEN'
    for k in ('positive_output','native_report'):
        assert ref(r/prior[k])['sha256'].lower()==prior[k.split('_')[0]+'_sha256'].lower()
s=(b/'decor.log').read_text(errors='replace')
def one(message,count=1):
    assert s.count(message)==count,(message,s.count(message))
one('decor_mesh_integration_test: OK')
one('100% tests passed, 0 tests failed out of 1')
for i in [1,2]:one(f'selective_mesh_lease_worker_case workers={i} PASS')
for a,c,o in [(0,0,0),(0,0,1),(0,1,0),(1,0,0)]:
    one(f'mesh_same_key_supersession push_overflow={a} capacity_reduction={c} running_old={o} PASS')
one('baked_zero_quota retained=1')
for i in range(5):one(f'same_frame_dirty mode={i} retained=1 revision=1 budget_retained=1 current=1 no_op=1')
for i in range(4):one(f'deferred_remesh mode={i} cleared=1 outcome=1')
one('deferred_capacity parked=256 owned=257 preserved=1',2)
one('deferred_capacity edge_publications=2 complete=1')
turns=0
left=256
while left:
    left-=max(1,left//4)
    turns+=1
one(f'pressure_wrap tail=1 exclusive=257 turns={turns} returned=257')
one('pressure_publish completed=257 builds=257 dirty=0 settled=1')
for main in [0,1]:
    for edit in [0,1]:
        one(f'retry_raa main={main} edit={edit} coalesced=1 real_debt=1 current=1 builds={edit+1}')
for i in range(3):one(f'cache_admission_debt mode={i} scheduled={int(i==2)} retained=1 successor=1')
for i in range(4):one(f'mesh_admission_owner mode={i} outcome={(i+1)%4} good=1')
import re
for col in (0,1):
    for done in (0,1):
        one(f'cache_mesh_removal column={col} completed={done} owner_retired=1 clean=1')
        one(f'cache_mesh_cancellation keep_dirty={col} completed={done} owner_retired=1 clean=1')
        one(f'cpu_replacement column={col} completed={done} current=1')
one('cache_remove_successor drawable=1 current=1 publications=1 dirty=0 active=0',4)
def driver(name):
    text=(b/(name+'.log')).read_text(errors='replace')
    assert '100% tests passed, 0 tests failed out of 1' in text and 'Skipped' not in text and 'Not Run' not in text
    assert name+' ...' in text and 'Passed' in text
    return text
s=driver('gpu_geometry_light_lifecycle_driver_test')
one('gpu_geometry_light_lifecycle_driver_test: PASS')
gl=list(map(int,re.search(r'replacement_gl ([0-9]+)[.]([0-9]+) invocations=([0-9]+) bindings=([0-9]+)',s).groups()))
assert gl[:2]>=[4,3] and min(gl[2:])>0
for mode in range(3):
    for phase in range(3):
        one(f'replacement_boundary mode={mode} phase={phase} retired=1 neighbor=1')
        one(f'replacement_publish mode={mode} phase={phase} current=1 settled=1')
s=driver('gpu_material_visibility_driver_test')
one('gpu_material_visibility_driver_test: PASS')
for phase in range(3):
    one(f'old_gpu_new_gpu phase={phase} preserved=1 current=1')
    for mode in range(7):
        one(f'gpu_pending_cancel mode={mode} phase={phase} boundary=1 current=1')
    for edit in range(2):
        one(f'old_gpu_new_cpu phase={phase} edit={edit} preserved=1 genuine=1 current=1')
s=driver('gpu_packed_settings_handoff_driver_test')
cutoffs=[]
for phase in range(6):
    matches=re.findall(f'packed_settings_handoff phase={phase} refusal_cutoffs=([0-9]+)',s)
    assert len(matches)==1 and int(matches[0])>0
    cutoffs.append(int(matches[0]))
for phase in range(3):
    for edit in range(2):
        one(f'old_gpu_new_cpu phase={phase} edit={edit} preserved=1 genuine=1 current=1 settings_switch=1')
status='PASS_J28_LIFECYCLE'
v=dict(status=status,source=reg['source']['sha256'],contract=ref(contract),artifacts=artifacts,
       result=dict(cpu_replacements=4,packed_replacements=9,gl=gl,settings_cutoffs=cutoffs,gpu_cancel=21,old_gpu_new_cpu=12,old_gpu_new_gpu=3,pressure_keys=257,turns=turns,builds=257,dirty=0,original_edges=2,explicit_retirement=255,coalescing=5,admission=3,retry_raa=4,same_key=4))
out=b/'verification.json'
if out.exists(): assert read(out)==v
else:save(out,v)
print(status)
