from pathlib import Path
import json,sys,hashlib,subprocess,os,time,shutil
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/a09-log-r1'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_A09_LOG_2026_12_13.json'
sys.path.insert(0,str(r/'tools'))
from engine_build_provenance import source_snapshot
spec=read(contract)

if not __debug__:raise RuntimeError('Assertions required')
from engine_build_provenance import validate_record
prior=Path(spec['prior']['path'])
assert ref(prior)==spec['prior'] and read(prior)['head']==spec['head']
assert read(prior)['status']=='PASS_COMMITTED_A09_OWNERS' and read(prior)['clean']
source=source_snapshot(r)
provenance=b/'release-provenance.json'
record=read(provenance)
validate_record(record,source,r/'bin/Cubatarium.exe')
assert record==read(r/'build/desktop-msvc/release-provenance.json')
assert record['git_sha']==spec['head'] and record['command']=='cmake --build build/desktop-msvc --config Release --target Cubatarium --parallel 8'.split()
outcomes={}
reports={}
before=read(b/'before.outcome.json')['source']
assert before!=source['sha256'] and before!=spec['source']
for k,cmd in spec['commands'].items():
 f=b/(k+'.outcome.json')
 j=read(f)
 outcomes[k]=ref(f)
 assert j['command']==cmd and 0<j['seconds']<=spec['timeout_seconds'][k]
 assert j['log']==ref(b/(k+'.log'))
 baseline=k.startswith('before')
 assert j['source']==(before if baseline else source['sha256'])
 assert j['exit_code']==int(k.startswith('before-'))
 if k in ('before','fixed','desktop'):continue
 if not baseline:assert j['exe']==ref(r/cmd[0])
 assert j['report']==ref(b/(k+'.json'))
 reports[k]=read(b/(k+'.json'))
 assert reports[k]['status']==('FAIL' if baseline else 'PASS')
for key in ('directory','banner'):
 old=reports['before-'+key]
 fixed=reports['fixed-'+key]
 assert old['injected'] and old['banner']==fixed['banner']==(key=='banner')
 assert all(fixed[k] for k in ('injected','stopped','restored','recovered','delivered','retired'))
 assert fixed['retained_after_failure']==fixed['observed']['blocks']==fixed['observed']['live']==0
 assert old['observed']['refusals']==fixed['observed']['refusals']==int(key=='directory')
 if key=='directory':assert old['stopped'] and not old['recovered'] and not old['delivered']
 else:assert not old['stopped'] and not old['restored'] and old['retained_after_failure']>0
warm=reports['logger']
assert warm['parallel_retired'] and warm['parallel_messages']==48 and not warm['failed_cases']
assert warm['final_blocks']==warm['final_bytes']==0
resource=reports['glog-resources']
assert not resource['failed_cases'] and resource['shutdown_allocates0_final0']
assert reports['runtime-inline']['allocation_free_under_persistent_refusal']
result=dict(source=source['sha256'],outcomes=outcomes,provenance=ref(provenance),cold={k:v for k,v in reports.items() if k.startswith(('before-','fixed-'))},warm_messages=warm['parallel_messages'],warm_cases=len(warm['cases']),config_cases=len(resource['refusal_cases']))
verification=dict(status='PASS_A09_LOG_ROLLBACK',result=result)
file=b/'verification.json'
if file.exists():assert read(file)==verification
else:save(file,verification)
print(verification['status'],result['warm_cases'],result['config_cases'])
