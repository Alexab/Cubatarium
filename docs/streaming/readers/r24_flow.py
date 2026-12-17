from pathlib import Path
import json,sys,hashlib,subprocess
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/r24-flow-refusal-r4'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_R24_FLOW_REFUSAL_R4_2026_12_12.json'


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
assert prior['head']==c['head'] and prior['clean'] and prior['R23_complete']
previous=linked(prior['verification'])
assert previous['source_sha256']==read(b.parent/'r23-flow-native-r1/registration.json')['source']['sha256']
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
plan=d/'ENGINE_REMEDIATION_REMAINING_PLAN_2026_12_03.json'
l=read(plan)['steps'][4]['live_domain_execution_contract']
m=l['record_only_source_execution']
h=b.parent/'n14-m07-release-r1'

prior_build=b.parent/'r23-flow-native-r1'
old_source=read(prior_build/'registration.json')['source']
changed={k for k in set(s['files'])|set(old_source['files']) if s['files'].get(k)!=old_source['files'].get(k)}
assert changed=={'src/App/Platform/TerrainSaveFailureProbe.h'}
path=next(iter(changed))
old_text=subprocess.check_output(['git','show',c['head']+':'+path]).decode().splitlines()
import re
current=(r/path).read_text()
a=current.index('      if(!face_only && !flow_only) {')
z=current.index('      if(!flow_only) RunTerrainProbePhase',a)
restored,count=re.subn(r'^( +)auto (\w+)_fixture_owner=std::make_unique<UWorld>\(nullptr,nullptr\);\n\1auto &\2=\*\2_fixture_owner;',r'\1UWorld \2(nullptr,nullptr);',current[a:z],flags=re.M)
assert count==12
new_text=(current[:a]+restored+current[z:]).splitlines()
crash=c['prior_crash']
assert linked(crash['outcome'])['exit_code']==1 and linked(crash['verdict'])['status']=='FAIL'
assert ref(Path(crash['log']['path']))==crash['log'] and '0xc00000fd' in Path(crash['log']['path']).read_text(errors='replace')
def unchanged(lines):
 start=next(i for i,line in enumerate(lines) if 'arrival.SetPhysicsFeatureFlags(seed_flags)' in line)
 end=next(i for i,line in enumerate(lines) if 'actual generation arrival seeds both signed sections' in line)
 assert any('if(!face_only && !flow_only)' in line for line in lines[:start])
 assert any('if(flow_only) RunTerrainProbePhase' in line for line in lines[end:])
 face=next(i for i,line in enumerate(lines) if i>end and 'if(!flow_only) RunTerrainProbePhase' in line)
 flow=next(i for i,line in enumerate(lines) if i>face and 'if(flow_only) RunTerrainProbePhase' in line)
 return lines[:start+1],lines[end:face],lines[flow:]
assert unchanged(old_text)==unchanged(new_text)
links={}
for n in range(17,24):
 key='R'+str(n)
 a=l[key+'_accepted_receipt']
 cert=linked(a)
 witness_path=Path(l[key+'_required_committed_witness']['path'])
 witness=read(witness_path)
 assert witness['clean'] and witness['receipt']==a and cert['status'].startswith('PASS')
 assert witness['status']==l[key+'_required_committed_witness']['status']
 assert subprocess.run(['git','merge-base','--is-ancestor',witness['head'],c['head']]).returncode==0
 proof=linked(cert['verification'])
 assert proof['source_sha256']==cert['source_sha256']
 assert read(Path(cert['contract']['path']))==linked(cert['contract'])
 links[key]=dict(receipt=a,witness=ref(witness_path),head=witness['head'])
assert proof['source_sha256']==old_source['sha256']
origin={item['id']:linked(item['original']) for item in c['originals']}
assert all(z['status']=='PASS' for z in origin.values())
assert proof['report']['flow_signed_publication']==origin['Q01-C1']['checks']
failed=linked(c['previous']['report'])
assert failed['status']=='FAIL' and failed['seed_arrival_bands']['fluid_frontier_depth']==12
assert linked(c['previous']['verdict'])['components']['terrain_save_failure']['status']=='FAIL'

build=read(b/'desktop.outcome.json')
assert build['exit_code']==0 and build['command']==[sys.executable,*c['build'].split()[1:]] and build['seconds']<2400
references.extend([ref(b/'desktop.outcome.json'),ref(prior_build/'registration.json')])
assert not x['flow_only'] and not route['flow_only_requested']
assert v['components']['terrain_save_failure']['mode']=='flat_section_publication'
keys=['flow_unpublished_demand','flow_admission_refusal','flow_seam_noop','mesh_overflow_successor']
assert all(x[k]==origin['Q01-R1'][k]==failed[k] for k in keys)
assert x['flow_unpublished_demand']['debt_retained'] and x['flow_unpublished_demand']['successor_queued']
assert x['mesh_overflow_successor']['inputs_current'] and x['mesh_overflow_successor']['section_current']
assert x['seed_arrival_bands']==dict(signed_sections=True,shore_coalesced=True,fluid_frontier_depth=12,
   section_depths=[6,12],after_expected_duplicates=12,after_upper_controls=14,actual_seed_completed=True)
assert [z['phase'] for z in x['flat_publication_steps']]==['unpublished','published','stale_geometry','replacement']
assert linked(c['prior_overlay']['result'])['face_repair_overlay']['current_successor'] is False
assert linked(c['prior_overlay']['verdict'])['status']=='FAIL'
assert all(x['face_repair_overlay'][k] for k in ('actual_overlay_published','current_successor','dependency_transferred','missing_peer_retained','same_state_refused'))
passes=x['overlay_passes']
assert 1<=len(passes)<=8 and [q['pass'] for q in passes]==list(range(len(passes)))
assert passes[-1]['publications_after']>passes[-1]['publications_before']
assert not passes[-1]['dependency'] and not passes[-1]['overlay']
assert len(x['face_repair_transitions'])==3 and all(t['current_successor'] and 1<=len(t['frames'])<=8 for t in x['face_repair_transitions'])
report=dict(overlay_passes=passes,prior_cases=links,originals=c['originals'],affected=path,flat={k:x[k] for k in keys+['seed_arrival_bands','flat_publication_steps']},signed=proof['report']['flow_signed_publication'])

evidence=dict(source_sha256=s['sha256'],references=references,seconds=o['seconds'],passed=passed,overall=v['status'],report=report)
if (b/'verification.json').exists():assert evidence==read(b/'verification.json')
else:save(b/'verification.json',evidence)
print(c['gate']['id'],passed,o['seconds'])
