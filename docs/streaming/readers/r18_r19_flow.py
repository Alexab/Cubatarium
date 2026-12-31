from pathlib import Path
import json,sys,hashlib,subprocess
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/r18-r19-flow-r1'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_R18_R19_FLOW_2026_12_12.json'

sys.path.insert(0,str(r/'tools'))
from engine_build_provenance import source_snapshot,validate_record
assert __debug__
s=source_snapshot(r)
assert read(b/'registration.json')==dict(source=s,contract=ref(contract))
validate_record(read(b/'release-provenance.json'),s,r/'bin/Cubatarium.exe')
assert ref(b/'world_owned_storage_test.exe')['sha256']==ref(r/'build/desktop-msvc/Release/world_owned_storage_test.exe')['sha256']

c=read(contract)
times={}
for key,line in zip(['build','positive','prefix','union','desktop'],c['commands'],strict=True):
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
assert prior['head']==c['head'] and prior['clean'] and prior['R17_complete']
r17=linked(prior['verification'])
union=b.parent/'r17-record-r1/union.json'
assert ref(union) in r17['references'] and read(b/'union.json')==read(union)
a=linked(c['b04'])
w=linked(c['witness'])
assert a['B04_complete'] and w['status']=='PASS_COMMITTED_ORIGINAL_B04_C01_C08_M04_OPEN'
assert subprocess.run(['git','merge-base','--is-ancestor',w['head'],c['head']]).returncode==0
assert c['original'] in linked(a['verification'])['refs']
old=linked(c['original'])
assert old['request_sizes']==[304] and old['case_name']=='default1024-all4-pressure-partial-replay'
positive=read(b/'positive.json')
assert positive['status'].startswith('PASS')
assert [x['selected_case'] for x in positive['cases']]==list(range(19))
assert all(x['passed'] and x['data_preserved'] and x['same_input_retry_complete'] for x in positive['cases'])
pair=[positive['cases'][13],read(b/'prefix.json')]
for row,prefix in zip(pair,[-1,0]):
 assert row['passed'] and row['selected_case']==13 and row['selected_prefix']==prefix
 assert row['common_source_before_node'] and row['semantic_source_before_node']
 assert row['observed_node_requests']==1 and row['data_preserved'] and row['same_input_retry_complete']
 if prefix<0:assert row['request_sizes']==[304]
 else:
  refusal=row['refusal']
  assert refusal['ordinary_refusals']==1 and refusal['bad_alloc_propagated'] and refusal['accepted_owner_and_data_preserved']
 q=row['pressure']
 assert q['accepted']==q['checked_generations']==1024 and q['refused']==8 and q['record_bytes']==304
 assert q['batch']==64 and q['keys']>=1025 and q['limit']==(q['keys']+63)//64
 for phase in ['blocked','first','remaining']:assert 1<=q[phase+'_passes']<=q['limit']
 result=row['consumer']
 assert all(result[k]==value for k,value in old['consumer'].items())
 assert result['replay_upper']==256 and result['predecessor_nodes']==q['keys']
assert pair[0]['pressure']==pair[1]['pressure']
references=[ref(contract),ref(union),ref(r/'bin/Cubatarium.exe')]
references.extend(ref(f) for f in sorted(b.iterdir()) if f.is_file() and f.name not in ['verification.json','postcommit-witness.json'])
v=dict(source_sha256=s['sha256'],references=references,times=times,positive_cases=19,pressure=q,consumer=result,refusal=refusal)
if (b/'verification.json').exists():assert v==read(b/'verification.json')
else:save(b/'verification.json',v)
print(q,result,refusal)
