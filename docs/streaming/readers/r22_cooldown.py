from pathlib import Path
import json,sys,hashlib,subprocess
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/r22-cooldown-r1'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_R22_COOLDOWN_2026_12_12.json'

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
 elif key=='scheduler':cmd[0]=str(b/line)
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
assert prior['head']==c['head'] and prior['clean'] and prior['R20_R21_complete']


previous=linked(prior['verification'])
old=b.parent/'r20-r21-sweep-r2/union.json'
assert ref(old) in previous['references'] and read(old)==read(b/'union.json')
cuts=read(b/'affected-cuts.json')
assert cuts['contract']==ref(contract)
original=linked(cuts['before'])
positive=read(b/'positive.json')
assert len(positive['cases'])==19 and positive['status'].startswith('PASS')
for x,y in zip(positive['cases'],original['cases'],strict=True):
 assert x['passed'] and x['selected_case']==y['selected_case'] and x['request_sizes']==y['request_sizes']
 assert x['data_preserved'] and x['same_input_retry_complete']
assert sum(len(x['request_sizes']) for x in positive['cases'])==40
assert read(b/'prefix.json')==read(b.parent/'r18-r19-flow-r1/prefix.json')
expected=[(i,k) for i in [14,18] for k in range(len(positive['cases'][i]['request_sizes']))]
assert len(expected)==13
for cmd,(i,k) in zip(cuts['commands'],expected,strict=True):
 target=b/f'cut-{i}-{k}.json'
 assert cmd==[str(b/'world_owned_storage_test.exe'),'--column-flow-record-writers-case',str(i),str(k),str(target)]
 outcome=read(target.with_suffix('.outcome.json'))
 assert outcome['command']==cmd and outcome['exit_code']==0 and outcome['seconds']<300
 x=read(target)
 assert x['passed'] and x['selected_case']==i and x['selected_prefix']==k
 assert x['refusal']['ordinary_refusals']>0 and x['refusal']['accepted_owner_and_data_preserved']
 assert x['common_source_before_node'] and x['semantic_source_before_node'] and x['data_preserved'] and x['same_input_retry_complete']
cool=read(b/'cooldown.json')
assert cool['status']=='PASS_COOLDOWN_REFUSAL_RENEWAL_AND_EXPIRY'
assert [(x['retry'],x['renew'],x['refusals']) for x in cool['cuts']]==[(i,j,1 if j else 3) for i in [False,True] for j in [False,True]]
p=cool['pressure']
assert p['frames']==96 and p['per_frame']==16 and p['per_lane']==48 and p['cleared']
import re
layout={k:int(v) for k,v in re.findall(r'(\w+)=(\d+)',(b/'scheduler.log').read_text())}
assert layout['world_record_empty_allocator_bytes']==layout['world_record_node_bytes']==304
assert layout['scheduler_empty_allocator_bytes']==1024*16+56+72
assert layout['scheduler_full_allocator_bytes']==layout['scheduler_peak_allocator_bytes']==layout['scheduler_empty_allocator_bytes']+1024*(56+72)

# Pinned x64 Release. A ring of 3 frames at 16 dispatches per frame.
# Expiry deques retain their spare blocks even while a lane is idle.
# Each map owns a sentinel and up to 48 list nodes, 8 -> 64 buckets.
# Charge both allocations across growth. Deque maps double up to 64.
# The observer counts outstanding allocations made during its epoch.
# Old bucket arrays predate the epoch and are never subtracted here.
assert p['clear_growth']==2*64*16
assert p['live_growth']==2*(48*32+64*16+64*16+64*8)
cooldown_lane=dict(nodes=(48+1)*32,buckets=(8+64)*16,blocks=64*16,pointer_maps=(32+64)*8)
cooldown=2*sum(cooldown_lane.values())
assert 0<=p['clear_growth']<=p['live_growth']<=p['peak_growth']<=cooldown
# ColumnFlowRecordDomain::ReplayKeys is 64. MSVC vector grows by 1.5x.
# A replay snapshot and deferred dispatch scratch live in successive scopes.
old_capacity=capacity=0
while capacity<64:
 old_capacity,capacity=capacity,max(capacity+1,capacity+capacity//2)
scratch=max((old_capacity+capacity)*8,16*32,32*8)
prices=read(b/'union.json')
n=sum(prices['live_domain']['parts'])
assert prices['map_requests']['total']==304*(n+1)
assert layout['scheduler_inline_bytes']<=p['executor_inline']
def charge(keys):
 fixed=p['executor_inline']+cooldown+layout['scheduler_full_allocator_bytes']+scratch
 if not 0<=keys<((2**64-1-fixed)//304):return None
 return fixed+(keys+1)*304
assert charge(n) and charge(n+1)-charge(n)==304
assert charge(-1)==charge((2**64-1)//304)==None
summary=dict(layout=layout,cooldown=cool,cooldown_lane=cooldown_lane,combined_cooldown= cooldown,
             scratch=scratch,checked_records=n,flow_requests_plus_executor=charge(n),
             record_store_inline_in_world_only=layout['world_record_store_inline_bytes'],
             actual_pressure_prefix_cases=13,current_request_positions=40)
references=[ref(contract),ref(old),ref(r/'bin/Cubatarium.exe')]
references.extend(ref(f) for f in sorted(b.iterdir()) if f.is_file() and f.name not in ['verification.json','postcommit-witness.json'])
v=dict(source_sha256=s['sha256'],references=references,times=times,summary=summary)
if (b/'verification.json').exists():assert v==read(b/'verification.json')
else:save(b/'verification.json',v)
print(summary)
