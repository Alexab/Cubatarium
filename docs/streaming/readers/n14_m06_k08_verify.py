from pathlib import Path
import json,sys,hashlib,subprocess
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/n14-m06-k08-aggregate-r1'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_M06_K08_AGGREGATE_2026_12_12.json'

c=read(contract)
h=b.parent/'n14-m06-k07-ingress-r1'
cases=read(d/'S4_02_N14_M06_FINITE_DOMAIN_CONTRACT_2026_12_12.json')['cases']
import sys;sys.stdout.reconfigure(encoding='utf-8')
import json,pathlib
d=r/'docs/streaming'
def j(s):return json.loads(next(d.glob('*'+s+'*.json')).read_text(encoding="utf-8-sig"))
p=j('REMAINING_PLAN')

m=p['steps'][4]['live_domain_execution_contract']['record_only_source_execution'];k=m['cardinality_bound_execution']

refs=[];mapping={};pins=[]
for i in range(1,8):
 t=k.get('K0%d_acceptance'%i,p['n14_m06_k04_acceptance_2026_12_12']['receipt']);t=t.get('receipt',t);refs.append(t)
 z=json.loads(pathlib.Path(t['path']).read_text(encoding="utf-8-sig"))
 key=f'K{i:02}'
 assert z[key+'_complete'] and z['status'].startswith('PASS')
 for entry in [t,z['verification']]:
  item=ref(Path(entry['path']))
  assert item['sha256']==entry['sha256']
  pins.append(item)
 path=Path(t['path']).resolve().relative_to(r).as_posix()
 assert json.loads(subprocess.check_output(['git','show',c['head']+':'+path]).decode('utf-8-sig'))==z
 if i==1:assert z['mapped_classes']==63 and list(z['source_groups'].values())==[5,6,6,11,28,7]
 if i==2:assert len(z['components'])==5
 if i==3:assert len(z['original_cases'])==8 and z['layout']['new_owned_fields']==0
 if i==4:assert len(z['mapping'])==8
 if i==5:assert (z['kinds'],z['apis'],sum(z['cutoffs'].values()))==(28,11,121)
 if i==6:assert len(z['mapping'])==7 and z['transitions']
 if i==7:assert len(z['fields'])==9 and z['transient']==read(h/'union.json')['transient']
 mapping[key]=dict(receipt=t,gate=cases[i-1]['gate'],verdict=z['status'])

sys.path.insert(0,str(r/'tools'))
from engine_build_provenance import source_snapshot,validate_record
source=source_snapshot(r)
registration=read(b/'registration.json')
assert registration['source']==source==read(h/'registration.json')['source']
assert registration['contract']==ref(contract)
assert c['head']==read(h/'postcommit-witness.json')['head']
validate_record(read(b/'release-provenance.json'),source,r/'bin/Cubatarium.exe')
target='src/World/Streaming/ColumnSweepDomain.h'
assert (b/'original.h').read_bytes()==(r/target).read_bytes()
assert (b/'omitted.h').read_bytes()==(r/target).read_bytes().replace(c['control_change'].encode(),b'')
altered=read(b/'changed.json')['files']
assert altered.pop(target)==ref(b/'omitted.h')['sha256']
assert altered=={n:s for n,s in source['files'].items() if n!=target}
for file in ['world_owned_storage_test.exe','async_relight_lifecycle_test.exe']:
 assert ref(b/file)['sha256']==ref(r/'build/desktop-msvc/Release'/file)['sha256']
assert ref(b/'world_owned_storage_test.exe')['sha256']!=ref(b/'omitted.exe')['sha256']
commands=c['commands']
runs={**commands['positive'],'negative-build':commands['control_build'],'negative':commands['control'],'restored-build':commands['restore_build'],'desktop':commands['desktop']}
times={}
for name,cmd in runs.items():
 outcome=read(b/(name+'.outcome.json'))
 assert outcome['exit_code']==0 and outcome['command']==cmd
 times[name]=outcome['seconds']
 if name in commands['positive'] and cmd[-1].endswith('.json'):
  data=read(Path(cmd[-1]))
  prior=h if name in ('raw','context','union') else b.parent/'n14-m06-k05-syncworld-r1'
  assert data['status'].startswith('PASS') and data['status']==read(prior/(name+'.json'))['status'],name
assert len(runs)==32
gate=d/'readers/n14_m06_k08_gate.py'
for name,rc in [('omitted',1),('union',0)]:
 record=read(b/(name+'.gate.json'))
 assert record['command'][2:]==[str(gate),str(b/(name+'.json')),str(h/'union.json')]
 check=subprocess.run(record['command'],capture_output=True,timeout=30)
 assert check.returncode==rc==record['exit_code'] and json.loads(check.stdout)==record['result']
assert read(b/'omitted.gate.json')['result']==dict(status='FAIL_DIRECT_INGRESS_OMITTED',missing=251)
assert read(b/'union.gate.json')['result']==dict(status='PASS',ingress=512674,total=566315)
mapping['K08']=dict(gate=cases[-1]['gate'],positive=list(commands['positive']),omission=read(b/'omitted.gate.json'),restoration=read(b/'union.gate.json'))
pins.extend(ref(file) for file in [contract,gate,h/'union.json',h/'postcommit-witness.json',Path(k['contract']['path']),Path(m['contract']['path']),r/'bin/Cubatarium.exe'])
pins.extend(ref(file) for file in sorted(b.iterdir()) if file.is_file() and file.name not in ['verification.json','postcommit-witness.json','final-witness.json'])
print('K08',len(pins),'refs',len(runs),'commands',round(sum(times.values()),2),'s')
if not (b/'verification.json').exists():save(b/'verification.json',dict(source_sha256=source['sha256'],mapping=mapping,seconds=times,references=pins))
