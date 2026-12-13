from pathlib import Path
import json,sys,hashlib,subprocess,os,time,shutil
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/a09-worlds-r1'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_A09_WORLDS_2026_12_13.json'
sys.path.insert(0,str(r/'tools'))
from engine_build_provenance import source_snapshot
spec=read(contract)

if not __debug__:raise RuntimeError('Assertions required')
from engine_build_provenance import validate_record
from engine_smoke_run import world_fingerprint
from copy import deepcopy
refs=[]
def evidence(path):
 refs.append(ref(path))
 return read(path)
for obj in [spec['prior'],spec['profile'],spec['provenance'],*spec['history']]:
 assert ref(Path(obj['path']))==obj
prior=read(Path(spec['prior']['path']))
assert prior['head']==spec['head'] and prior['status']=='PASS_COMMITTED_A09_STORAGE' and prior['clean']
source=source_snapshot(r)
assert source['sha256']==spec['source']
validate_record(read(Path(spec['provenance']['path'])),source,r/'bin/Cubatarium.exe')
assert ref(r/'bin/config.json')==spec['config'] and world_fingerprint(r/spec['world'])==spec['source_world_sha256']
reports={}
for k,cmd in spec['commands'].items():
 outcome=evidence(b/(k+'.outcome.json'))
 assert outcome['command']==cmd and outcome['source']==spec['source'] and 0<outcome['seconds']<=spec['timeout_seconds'][k]
 assert outcome['log']==ref(b/(k+'.log')) and outcome['exit_code']==(2 if k=='reapply' else 0)
 if k not in ('units','reapply'):
  reports[k]=evidence(b/(k+'.json'))
  assert reports[k]['status'].startswith('PASS')
world=reports['worldowned']
members=reports['member-callbacks']
roots=reports['root-storage']
ops=reports['operations']
for t in (world,members,roots,ops):assert t['selected_final_live']==0
assert world['identity_domain_coverage_controls'] and world['context_and_unknown_callback_controls']
assert world['ordinary_query_allocate0'] and world['ordinary_equality_checks']==48
assert len(world['cases'])==len(world['ordinary_observations'])==12
assert len({(z['descriptor'],z['image_mode']) for z in world['cases']})==12
for c,o in zip(world['cases'],world['ordinary_observations']):
 assert all(c[k]==o[k] for k in ('descriptor','image_mode'))
 assert len(c['callback_requests'])==10 and o['peak']<=c['transition_upper']
 for k in ('cold','active','spawn'):
  assert len(c[k])==12 and c['callback_requests'][0]<=c[k][5]
  assert sum(c[k])+c['lighting_requests']+sum(c['callback_requests'][1:])==o[k]
assert members['slots']==35 and members['unique_cells']==33 and members['unknown_callback_not_invoked']
assert members['owner_references_unchanged'] and members['reference_owners_match'] and members['query_allocate0']
assert roots['alias_origin_domain_overflow_controls'] and roots['weak_reserved']>0 and len(roots['ordinary_cases'])==5
act=reports['actions']
assert act==reports['repeat'] and all(act[k] for k in ('exception','retired','successor','unknown_rejected','merge_transition'))
assert ops['move_before_invoke_successor'] and ops['phase_owner_history_controls'] and ops['unknown_action_not_invoked']
assert ops['ordinary_equality_checks']==30 and ops['query_allocate0'] and act['query_attempts']==0
assert [j['kind'] for j in ops['actions']]==list(range(1,7))
for j in ops['actions']:assert j['total']==sum(j['captured'])+j['implementation']
outer,inner=ops['actions'][4:]
assert act['outer']==outer['total'] and act['nested']==act['outer']+inner['total']
assert ops['total']==ops['additional']+ops['wrapper_overlap'] and ops['wrapper_overlap']==outer['implementation']
assert ops['additional']==sum(ops['runner_cleared'])+sum(outer['captured'])
whole=reports['whole']
assert not whole['failures'] and whole['ordinary_source']['coverage']==255 and whole['missing_family_refusal_count']==8
assert len(whole['checks'])==9 and all(i['passed'] for i in whole['checks'])
assert len(whole['refusals'])==7 and all(i['passed'] and i['retry'] for i in whole['refusals'])

v=evidence(b/'reapply/smoke-verdict.json')['components']
untested=[k for k,t in v.items() if t['status']=='UNTESTED']
assert untested==['route','inspection','visual','fixture_opaque_depth','performance']
assert all(t['status'] in ('PASS','UNTESTED') for t in v.values())
for k in ('runtime','startup','observation','normal_shutdown','generation_shutdown','build_provenance'):
 assert v[k]['status']=='PASS'
assert v['runtime']['exit_code']==0 and v['build_provenance']['record_sha256']==spec['provenance']['sha256']
def trace(name):
 path=b/'roots'/(name+'.txt')
 refs.append(ref(path))
 rows=[list(map(int,line.split())) for line in path.read_text().splitlines()]
 assert len(rows)==2
 return rows
callbacks=trace('callback-owners')
entries=trace('apply-entry')
owners=trace('owner-domain')
profiles=trace('rebuild-profile')
plans=trace('pack-preflight')
assert [row[:3] for row in entries]==[[1,0,1],[3,0,1]]
assert callbacks[0][0]<callbacks[1][0]
def check_apply(cb,entry,owner,profile,plan):
 revision,current,count,member,generator,other,checked,widgets,wrappers,captured,runner,executing,extra,total=cb
 assert min(cb)>=0 and revision==entry[3]==owner[0] and current==owner[1]==1
 assert count==45 and checked==127 and wrappers<=member
 assert extra==captured+runner+executing
 assert total==member+generator+other+widgets+extra==entry[7]==plan[10]
 assert entry[5]==1 and entry[6]==sum(entry[10:28])==owner[20]==profile[2]
 assert profile[0]==profile[11]==2**18-1 and entry[8]==profile[1]==511
 assert profile[4]==entry[32] and profile[9]==profile[13]==profile[14]==1 and profile[12]==0
for args in zip(callbacks,entries,owners,profiles,plans):check_apply(*args)

def phase_check(i,phase,t,u):
 assert t['entrypoint']==u['entrypoint']=='flight' and t['phase']==u['phase']==phase
 assert t['launcher'] and t['valid'] and t['stable'] and t['joined']
 assert t['row_controls']==[18,18,True] and t['callback_controls']==[45,45,7,8,True]
 proj=t['member_projection']
 assert proj['reject_missing'] and proj['reject_stale'] and len(proj['slots'])==18
 assert proj['owner_total']==proj['total']==sum(proj['slots'])
 h=u['root_storage']
 w=u['world_owned_storage']
 m=u['member_callback_storage']
 a=u['application_operations']
 for part in (h,w,m,a):assert part['status']=='PASS' and not part['whole_runtime_complete']
 assert u['worlds']==t['worlds']==t['member_worlds']==w['worlds']==m['worlds']==len(w['rows'])==len(m['rows'])==1
 assert h['blocks']==h['expected_blocks']==[1]*5 and h['expired']==[0]*5
 for k in ('objects','coallocated','epoch_static_inline'):assert h[k]==roots[k]
 assert sorted(x['kind'] for x in h['rows'])==[0]*4+[1,2]+[3]*3+[4]*2
 for x in h['rows']:
  k=x['kind']
  assert x['supported'] and x['present'] and not x['expired_weak']
  assert x['requested']==h['coallocated'][k] and x['inline_bytes']==h['objects'][k]
 assert h['requested']==sum(h['coallocated'])
 for k in ('generation_layout','lighting_layout','parent_inline'):assert w[k]==world[k]
 assert not w['parent_shells_counted_here'] and w['parent_inline'][0]==h['objects'][0]
 row=w['rows'][0]
 assert row['supported'] and row['borrowed_context_matches'] and row['generation_present']
 g=row['generation_requests']
 c=row['callback_requests']
 assert len(g)==12 and len(c)==len(row['callback_capture_inline'])==len(row['callback_present'])==10
 assert min(g+c)>=0 and c[0]<=g[5] and row['lighting_requests']>0
 assert sum(g)+row['lighting_requests']+sum(c[1:])==row['requested']==w['requested']
 cells=m['rows'][0]
 assert m['slots_per_world']==35 and m['unique_cells']==[33,35][i] and m['aliases']==0
 assert cells['provided']==2**35-1 and cells['supported'] and not cells['unknown_types']
 assert cells['slot_supported']==[True]*35 and len(cells['requests'])==35
 assert m['requested']==sum(cells['requests'])
 s=t['action_storage']
 ui=t['widget_callbacks']
 assert len(a['actions'])==2 and a['runner_supported'] and len(a['runner_requests'])==6
 for x in a['actions']:assert x['supported'] and x['total']==x['implementation']+sum(x['captured'])
 assert s['wrappers']==sum(x['implementation'] for x in a['actions'])==a['wrappers_already_in_member_storage']<=m['requested']
 assert s['captured']==sum(sum(x['captured']) for x in a['actions'])
 assert s['runner']==sum(a['runner_requests']) and not s['depth'] and not s['executing']
 assert s['additional']==s['runner']+s['captured']==a['additional'] and a['total']==s['additional']+s['wrappers']
 assert ui['supported'] and ui['total']==sum(ui['bytes'])
 joined=m['requested']+g[5]+sum(c[1:])+ui['total']+s['additional']
 assert joined==ui['joined']==s['joined']
 assert callbacks[i][3:]==[m['requested'],g[5],sum(c[1:]),ui['checked'],ui['total'],s['wrappers'],s['captured'],s['runner'],s['executing'],s['additional'],joined]
 return dict(shells=h['requested'],world_children=w['requested'],member_cells=m['unique_cells'],callbacks=joined,runner=s['runner'],owner_slots=proj['total'],apply_slots=entries[i][6])
phases={}
for i,phase in enumerate(('menu','in-game')):
 t=evidence(b/'roots'/(phase+'.json'))
 u=evidence(b/'domain'/('flight-'+phase+'.json'))
 phases[phase]=phase_check(i,phase,t,u)
 for key,field in [('root_storage','duplicate'),('world_owned_storage','missing'),('member_callback_storage','invalid'),('application_operations','overlap')]:
  bad=deepcopy(u)
  obj=bad[key]
  if field=='duplicate':obj['rows'].append(obj['rows'][0])
  if field=='missing':obj['rows'].clear()
  if field=='invalid':obj['rows'][0]['slot_supported'][0]=False
  if field=='overlap':obj['additional']+=1
  try:phase_check(i,phase,t,bad)
  except AssertionError:continue
  raise AssertionError(field)
result=dict(phases=phases,callbacks=callbacks,fixture_worlds=len(world['cases']),nested=act['nested'],snapshot_rejections=8,untested=untested,refs=refs,source=spec['source'])
verification=dict(status='PASS_A09_WORLDS',result=result)
out=b/'verification.json'
if out.exists():assert read(out)==verification
else:save(out,verification)
print(verification['status'],phases)
