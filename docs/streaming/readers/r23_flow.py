from pathlib import Path
import json,sys,hashlib,subprocess
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/r23-flow-native-r1'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_R23_FLOW_NATIVE_2026_12_12.json'


sys.path.insert(0,str(r/'tools'))
from engine_build_provenance import source_snapshot,validate_record
from engine_smoke_run import world_fingerprint
assert __debug__
s=source_snapshot(r)
c=read(contract)
assert read(b/'registration.json')==dict(source=s,contract=ref(contract))
exe=r/'bin/Cubatarium.exe'
validate_record(read(b/'release-provenance.json'),s,exe)
def linked(x):
 p=Path(x['path'])
 assert ref(p)==x
 return read(p)
prior=linked(c['prior'])
assert prior['head']==c['head'] and prior['clean'] and prior['R22_complete']
previous=linked(prior['verification'])
assert previous['source_sha256']==s['sha256']
assert ref(r/'bin/config.json')==c['config'] and world_fingerprint(r/c['world'])==c['source_world_sha256']
o=read(b/'smoke.outcome.json')
assert o['command']==c['native'] and o['exit_code']==2 and 0<o['seconds']<c['timeout_seconds']['native']
assert all(o[k] for k in ('source_equal','config_equal','world_equal','lease_absent'))
native=b/'native'
route=read(native/'route.json')
assert route['source_world_sha256']==c['source_world_sha256'] and route['git_sha']==c['head']
assert route['exe_sha256']==ref(exe)['sha256'] and route['flat_publication_requested']
assert read(native/'config.flat-publication.json')['render']['lighting_mode']=='flat'
v=read(native/'smoke-verdict.json')
assert v['status']=='UNTESTED'
passed=['runtime','startup','observation','normal_shutdown','generation_shutdown','build_provenance','terrain_save_failure','save_error_ui']
assert all(v['components'][k]['status']=='PASS' for k in passed)
assert not any(item['status']=='FAIL' for item in v['components'].values())
x=read(native/'terrain-save-probe/report.json')
assert x['status']=='PASS' and x['variant']=='flat_publication'
references=[ref(y) for y in [contract,b/'registration.json',b/'release-provenance.json',exe,b/'smoke.outcome.json',native/'route.json',native/'smoke-verdict.json',native/'terrain-save-probe/report.json',native/'config.flat-publication.json']]

assert route['flow_only_requested'] and x['flow_only']
assert v['components']['terrain_save_failure']['mode']=='flow_signed_publication'
fields=['flow_forget','flow_signed_publication','flow_metadata_lifetime','flow_cooldown_expiry','flow_capacity','flow_world_lifecycle','world_record_allocator','column_record_interest_retirement','column_history_pressure']
report={k:x[k] for k in fields}
def flags(obj,keys):
 assert all(obj[k] is True for k in keys.split())
for field in ('flow_forget','flow_metadata_lifetime','flow_cooldown_expiry','world_record_allocator'):
 assert [z['mode'] for z in x[field]]==[0,1,2]
for z in x['flow_forget']:flags(z,'cooldown_released forgotten isolated repeat_noop')
for z in x['flow_metadata_lifetime']:
 flags(z,'absent_not_stored clear_retires_metadata retry_expired')
 assert z['retry_counts_by_age']==[1,1,0]
for z in x['flow_cooldown_expiry']:
 assert z['before']==1 and z['counts_by_age']==[1,1,0] and z['receipts_after']==0 and z['exact']
for z in x['world_record_allocator']:
 assert z['records_before']>0 and z['bytes_before']==304*(z['records_before']+1)
 assert z['bytes_after']==z['empty_baseline_bytes']==304 and z['returned_to_baseline']
assert [(z['mode'],z['round']) for z in x['flow_signed_publication']]==[(i,j) for i in range(3) for j in range(2)]
for z in x['flow_signed_publication']:
 flags(z,'both_current both_dirty merged')
 assert z['dispatched']==1
flags(x['flow_world_lifecycle'],'current_successor destructor_retired foreign_preserved old_owner_retired retargeted world_records_retired')
flags(x['flow_capacity'],'actual_current_successor automatic_readmission refused_intent_retained')
assert x['flow_capacity']['limit']==1024
flags(x['column_record_interest_retirement'],'current_publication fresh_intent fresh_stage orphans_gone protected_owners_kept released_owners_retired')
flags(x['column_history_pressure'],'fully_retired holds_preserved latest_preserved')
pos=b.parent/'r22-cooldown-r1/positive.json'
assert ref(pos) in previous['references']
references.append(ref(pos))
rows=read(pos)['cases']
assert all(rows[i]['passed'] and rows[i]['selected_case']==i for i in (1,16,17))
g=rows[17]['consumer']
for prefix in ['flow','ticket']:assert g['new_'+prefix+'_generation']>g['old_'+prefix+'_generation']
report['generation']=g

evidence=dict(source_sha256=s['sha256'],references=references,seconds=o['seconds'],passed=passed,overall=v['status'],report=report)
if (b/'verification.json').exists():assert evidence==read(b/'verification.json')
else:save(b/'verification.json',evidence)
print(c['gate']['id'],passed,o['seconds'])
