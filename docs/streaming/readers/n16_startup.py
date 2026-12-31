from pathlib import Path
import json,sys,hashlib,subprocess
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/n16-startup-r2'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_N16_STARTUP_R2_2026_12_12.json'

sys.path.insert(0,str(r/'tools'))
from engine_build_provenance import source_snapshot,validate_record
assert __debug__
s=source_snapshot(r)
assert read(b/'registration.json')==dict(source=s,contract=ref(contract))
validate_record(read(b/'release-provenance.json'),s,r/'bin/Cubatarium.exe')
assert ref(b/'world_owned_storage_test.exe')['sha256']==ref(r/'build/desktop-msvc/Release/world_owned_storage_test.exe')['sha256']
prior=b.parent/'n15-union-r2'
times={}
for key,line in zip(['build','union','terrain','lifecycle','protocol','five','desktop'],read(contract)['commands']):
 result=read(b/(key+'.outcome.json'))
 assert result['exit_code']==0 and result['command'][1]==line.split()[1]
 times[key]=result['seconds']
 if key in ['build','desktop']:continue
 row=read(b/(key+'.json'))
 assert row['status'].startswith('PASS') and 'exception' not in row
 if key=='union':assert row==read(prior/'union.json')
 if key in ['protocol','five','terrain']:assert all(t['passed'] for t in row['cases'])
life=read(b/'lifecycle.json')
assert all(life['cases'].values()) and life['expired_world_escaped_families']==8
assert life['budgeted_quiesce_ticks']<32 and life['all_frame_entry_pause_flags']
data=read(b/'terrain.json')
rows=data['handoffs']
for row in rows:
 p=row['parts'];terrain=row['terrain']
 assert len(p)==7 and min(p)>=0 and sum(p)==row['total'] and (sum(p)+1)*304<2**64
 assert p[4]==terrain[0] and p[1]>=terrain[4] and p[3]>=terrain[2]+terrain[3]+terrain[5] and p[5]>=row['records']
 assert sum(p)>=sum(terrain)
phases=[x for x in rows if x['label'] in ['before-frame','frame','entry','warmup','entered','paused','resumed','retired']]
assert [x['label'] for x in phases]==['before-frame','frame','entry','warmup','entered','paused','resumed','retired']
assert phases[0]['frame']!=phases[1]['frame'] and len({x['entry'] for x in phases[2:5]})==3
assert all(x['parts'][4]>=1 for x in phases)
assert any(x['terrain'][4]>0 for x in rows)
assert any(x['terrain'][5]>=8 and x['terrain'][2]==25 and x['terrain'][3]>0 for x in rows)
cases={x['id'].removeprefix('CANDIDATE_'):x['detail'] for x in data['cases']}
for family,indices in [('PUBLIC',dict(initial=0,refused=1,after_retry=2)),('DIRECT',dict(before=4,after=5)),
 ('WORKER',dict(prepared=6,active=7,returned=8,retarget=9)),('SCHEDULER',dict(ready=11,installed=12)),
 ('IO',dict(pending=13,installed=14))]:
 for event,index in indices.items():
  expected=cases[family][event]
  assert rows[index]['terrain']==expected['parts_R_H_E_G_Qs_Qc'] and sum(rows[index]['terrain'])==expected['upper']
assert len(rows)>=40 and rows[9]['terrain'][5]==8 and rows[10]['terrain'][5]==0
assert rows[11]['terrain'][4]>0 and rows[12]['terrain'][4]==0
assert len(cases['DISK'])==4
for i,x in enumerate(cases['DISK']):
 assert x['installed']['parts_R_H_E_G_Qs_Qc']==rows[15+i]['terrain']
assert len({x['streaming_revision'] for x in phases[4:]})==4
ticks=[x for x in rows if x['label']=='quiesce-tick']
assert 7<=len(ticks)<=32
assert all(a['streaming_revision']<b['streaming_revision'] for a,b in zip(rows[26:27+len(ticks)],rows[27:28+len(ticks)]))
assert sorted(set(t['phase'] for t in ticks))==list(range(1,8))
assert [t['phase'] for t in ticks]==sorted(t['phase'] for t in ticks)
assert all(t['quiesced']==(t['phase']==7) and t['parts'][4]>=1 for t in ticks)
assert rows[26]['label']=='quiesce-begin' and rows[27+len(ticks)]['label']=='quiesce-resume'
assert rows[-5]['label']=='retired' and rows[-4]['label']=='departing' and rows[-4]['terrain'][5]==8
assert len(data['overlap'])==3
for count,base,joined in zip([8,7,0],rows[-3:],data['overlap']):
 assert base['label']=='replacement' and base['terrain'][5]==0 and base['parts'][4]>=1
 parts=base['parts'][:];parts[3]+=count
 assert joined==dict(old=count,parts=parts,total=base['total']+count)
import csv,collections
from engine_smoke_run import world_fingerprint
c=read(contract)
out=read(b/'smoke.outcome.json')
assert out['command']==c['native'] and out['exit_code']==2 and out['seconds']<360
assert all(out[k] for k in ('source_equal','config_equal','world_equal','lease_absent'))
assert ref(r/'bin/config.json')==c['config'] and world_fingerprint(r/c['world'])==c['source_world_sha256']
smoke=read(b/'native/smoke-verdict.json')
assert smoke['status']=='UNTESTED'
passed=['runtime','startup','observation','normal_shutdown','generation_shutdown','build_provenance']
assert all(smoke['components'][k]['status']=='PASS' for k in passed)
ring=smoke['components']['startup']['evidence']
assert ring['columns']==ring['expected_columns']==81 and ring['sections']==ring['expected_sections']==1944
assert not any(ring[k] for k in ('unknown_sections','light_unready_sections','missing_data_columns','publication_unready_sections'))
with (b/'frame.csv').open() as fp:trace=list(csv.reader(fp))
assert 0<len(trace)<c['trace_limit']==32768
original=c['r1']
assert all(ref(Path(original[k]['path']))==original[k] for k in ['contract','trace','result'])
assert len(Path(original['trace']['path']).read_bytes().splitlines())==4096
frames=collections.defaultdict(list)
failures=[]
stages=['face','recovery','flow','pre_gpu','rebuild','second_gpu','async','extra_gpu','relight']
counts=collections.Counter()
attempts=collections.Counter();early=0;owner_retries=0
for i,row in enumerate(trace):
 frame,stage,budget,schedule,retry,distance=map(int,row[:6])
 assert distance==4 and 0<=stage<9 and frame>=0
 if row[6]!='ok':
  failures.append(dict(index=i,row=row))
  continue
 assert len(row)==26
 attempt,refresh,blocked,scheduler=map(int,row[22:])
 assert 1<=attempt<=4 and 0<=refresh<attempt
 attempts[str(attempt)]+=1
 owner_retries+=refresh
 if frame==0 and stage==8 and budget==48:
  early+=1
  assert blocked and not scheduler
 radius,previous,delta,dirty,resident,async_mesh,max_drain=map(int,row[7:14])
 parts=list(map(int,row[14:21]))
 assert radius==5 and sum(parts)==int(row[21]) and min(parts)>=0
 assert parts[5]>=previous+delta and (1+sum(parts))*304<2**64
 if frame:
  frames[frame].append(stage)
  assert async_mesh==1
  if stage==0:assert 1<=budget<=8
  if stage==4:assert budget>=0 and schedule>=0
 counts[stages[stage]]+=1
assert frames and sorted(frames)==list(range(1,max(frames)+1))
for stages_seen in frames.values():
 assert stages_seen==[8,0]+([1] if 1 in stages_seen else [])+[2,3,4]+([5] if 5 in stages_seen else [])+[6]+([7] if 7 in stages_seen else [])
assert len(counts)==9 and not failures and early>0
report=dict(read_attempts=dict(attempts),owner_retries=owner_retries,early=early,observations=len(trace),successful_by_stage=dict(counts),frames=len(frames),startup_incomplete=failures,components_passed=passed,smoke=smoke['status'])
plan=d/'ENGINE_REMEDIATION_REMAINING_PLAN_2026_12_03.json'
l=read(plan)['steps'][4]['live_domain_execution_contract']
m=l['record_only_source_execution']
h=b.parent/'n14-m07-release-r1'
inputs=[(l['N09_accepted_receipt'],l['N09_required_committed_witness'])]
for name in ['generation','io','cooperative','direct_mutation']:
 item=l[name+'_source_execution']
 assert item['cases_complete']==item['cases_total']==8
 inputs.append((item['certificate'],item['required_postcommit_witness']))
for n in ('N14','N15'):
 inputs.append((l[n+'_accepted_receipt'],l[n+'_required_committed_witness']))
for n in ('handoff','transition','frame'):
 inputs.append((l['N16_'+n+'_receipt'],l['N16_'+n+'_witness']))
gates=read(Path(l['contract']['path']))['cases'][8:16]
assert [t['id'] for t in gates]==[f'N{i:02}' for i in range(9,17)]
links=[]
for a,t in inputs:
 cert=Path(a['path']).resolve();wpath=Path(t['path']).resolve()
 w=read(wpath)
 assert ref(cert)['sha256']==w['receipt']['sha256']==a['sha256']
 assert w['status']==t['status'] and w['clean']
 assert subprocess.run(['git','merge-base','--is-ancestor',w['head'],c['head']]).returncode==0
 links.append(dict(receipt=ref(cert),committed_witness=ref(wpath),head=w['head']))
assert len(read(Path(inputs[-1][0]['path']))['frame_report']['startup_incomplete'])==20
for i in range(7):gates[i]['proof']=links[i]
gates[7].update(prior=links[7:],startup=ref(contract),native=report)

refs=[ref(f) for f in [b/'native/smoke-verdict.json',b/'native/route.json']]
refs+=[ref(f) for f in [contract,prior/'union.json',r/'bin/Cubatarium.exe']]
refs.extend(ref(f) for f in sorted(b.iterdir()) if f.is_file() and f.name not in ['verification.json','postcommit-witness.json'])
v=dict(mapping=gates,frame_report=report,source_sha256=s['sha256'],references=refs,times=times,rows=rows,overlap=data['overlap'])
if (b/'verification.json').exists():assert v==read(b/'verification.json')
else:save(b/'verification.json',v)
print(report);print('checked',len(rows),'handoffs',len(refs),'references')
