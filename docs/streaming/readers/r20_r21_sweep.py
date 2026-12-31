from pathlib import Path
import json,sys,hashlib,subprocess
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/r20-r21-sweep-r2'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_R20_R21_SWEEP_R2_2026_12_12.json'

sys.path.insert(0,str(r/'tools'))
from engine_build_provenance import source_snapshot,validate_record
assert __debug__
s=source_snapshot(r)
assert read(b/'registration.json')==dict(source=s,contract=ref(contract))
validate_record(read(b/'release-provenance.json'),s,r/'bin/Cubatarium.exe')
assert ref(b/'world_owned_storage_test.exe')['sha256']==ref(r/'build/desktop-msvc/Release/world_owned_storage_test.exe')['sha256']

c=read(contract)
times={}
for key,line in zip(c['steps'],c['commands'],strict=True):
 result=read(b/(key+'.outcome.json'))
 cmd=line.split()
 if key=='desktop':cmd[0]=sys.executable
 elif key!='build':
  cmd[0]=str(b/'world_owned_storage_test.exe')
  cmd[-1]=str(b/(key+'.json'))
 assert result['exit_code']==0 and result['command']==cmd
 times[key]=result['seconds']
 assert 0<times[key]<c['timeout_seconds'].get(key,300)
def linked(x):
 p=Path(x['path'])
 assert ref(p)==x
 return read(p)
prior=linked(c['prior'])
assert prior['head']==c['head'] and prior['clean'] and prior['R18_R19_complete']

previous=linked(prior['verification'])
union=b.parent/'r17-record-r1/union.json'
assert ref(union) in previous['references']
u=read(b/'union.json')
history=u.pop('history')
assert u.pop('history_final_bytes')==608 and u==read(union)
cases={}
for k,prefix,n in [('union','U0',6),('retention','G',7),('metadata','Q',6),('five','F0',6),('deferred','D0',4),('marker','M0',5),('retry','R0',6)]:
 row=read(b/(k+'.json'))
 assert row['status'].startswith('PASS') and 'exception' not in row
 assert all(x['passed'] for x in row['cases'])
 cases[k]={x['id']:x['detail'] for x in row['cases']}
 assert set(cases[k])=={prefix+str(i) for i in range(1,n+1)},k
assert cases['five']['F02']['actual_guard_mask']==31
assert cases['metadata']['Q5']['owner_removal_sequence']==[29,28,24,16,0]
assert [x[1] for x in u['sweep_retry']]==[0,0,0,1]
def total(v):
 assert len(v)==9 and min(v)>=0 and sum(v[:8])==v[8] and 304*(1+v[8])<2**64
 return v[8]
for k,x in u['sweep'].items():
 before,after=x['before'],x['after']
 assert total(before)>=total(after)
 if k in ['failed','zero','partial']:
  assert before==after and not x['tightened'] and x['returned']==(k!='failed')
 else:
  assert k in ['complete','cap'] and x['tightened'] and x['live']<=after[5]<=x['limits'][1]
t=u['transient']
assert t['retry_count']==96 and t['phase']>0 and t['direct']>0
assert total(t['base'])+t['phase']+t['direct']==total(t['joined'])==sum(u['live_domain']['parts'])
assert t['base'][:7]==t['joined'][:7] and 304*(1+total(t['joined']))==u['map_requests']['total']
for key in ('contract','registration','outcome','result'):linked(c['previous'][key])
assert linked(c['previous']['result'])['exception']==c['previous']['failure']
assert len(history)==48 and any(row['visits']>32 for row in history)
prior_deferred=0
live=1
for row in history:
 before,after=row['before'],row['after']
 assert row['start']==live and before[5]==live+96<=162
 assert row['early']==prior_deferred+48-row['deferred']>=0
 prior_deferred=row['deferred']
 assert row['entering']==before[5]-row['early']
 assert min(32,row['entering'])<=row['visits']<=row['entering']
 assert 0<=row['entering']-row['live']<=row['visits']
 assert 0<=row['deferred']<=33 and 0<=row['markers']<=33+row['deferred']
 live=row['live']
 assert 1+row['deferred']<=live<=after[5]==33+row['deferred']<=66
 assert row['bytes']==[304*(1+before[5]),304*(1+live)]
 assert after[2]<=33 and after[3]<=after[5]
 assert all(after[i]<=before[i] for i in range(8)) and total(after)<total(before)
references=[ref(contract),ref(union),ref(r/'bin/Cubatarium.exe')]
references.extend(ref(f) for f in sorted(b.iterdir()) if f.is_file() and f.name not in ['verification.json','postcommit-witness.json'])
report=dict(rounds=len(history),births=96*len(history),policy=dict(before=162,after=66,focus=1,budget=32),final_bytes=608,
            extended_rounds=sum(x['visits']>32 for x in history),early_removals=sum(x['early'] for x in history),transient=t,owner_cases={k:list(x) for k,x in cases.items()})
v=dict(source_sha256=s['sha256'],references=references,times=times,report=report)
if (b/'verification.json').exists():assert v==read(b/'verification.json')
else:save(b/'verification.json',v)
print(report)
