from pathlib import Path
import json,sys,hashlib,subprocess
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/r17-record-r1'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_R17_RECORD_2026_12_12.json'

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
 if key=='union':
  pricing=row.pop('map_requests')
  assert row==read(prior/'union.json')
  live=row['live_domain']
  n=sum(live['parts'])
  assert n==live['total'] and n>=live['parts'][5]>=pricing['reserved']>=pricing['live']
  assert pricing['unit']==304 and pricing['layout_rejected']
  assert pricing['allocations']==pricing['live']+1
  assert pricing['allocated']==304*pricing['allocations']
  assert pricing['pending']==304*(pricing['reserved']-pricing['live'])
  assert pricing['additional']==304*(n-pricing['reserved'])
  assert pricing['allocated']+pricing['pending']+pricing['additional']==pricing['total']==304*(n+1)
  assert row['transient']['birth_expired'] and row['transient']['retry_count']==96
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

c=read(contract)
old=Path(c['prior']['path'])
assert ref(old)==c['prior']
w=read(old)
assert w['head']==c['head'] and w['clean'] and w['N16_complete']
assert ref(Path(w['receipt']['path']))==w['receipt']
assert ref(Path(w['verification']['path']))==w['verification']
assert all(t<c['timeout_seconds'].get(k,300) for k,t in times.items())
references=[ref(contract),ref(prior/'union.json'),ref(r/'bin/Cubatarium.exe')]
references.extend(ref(f) for f in sorted(b.iterdir()) if f.is_file() and f.name not in ['verification.json','postcommit-witness.json'])
v=dict(source_sha256=s['sha256'],references=references,times=times,n=n,pricing=pricing,handoffs=len(rows),previous=c['prior'])
if (b/'verification.json').exists():assert v==read(b/'verification.json')
else:save(b/'verification.json',v)
print(n,pricing,len(rows))
