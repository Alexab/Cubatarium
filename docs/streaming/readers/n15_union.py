from pathlib import Path
import json,sys,hashlib,subprocess
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/n15-union-r2'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_N15_UNION_2026_12_12.json'

sys.path.insert(0,str(r/'tools'))
from engine_build_provenance import source_snapshot,validate_record
assert __debug__
s=source_snapshot(r)
assert read(b/'registration.json')==dict(source=s,contract=ref(contract))
validate_record(read(b/'release-provenance.json'),s,r/'bin/Cubatarium.exe')
assert ref(b/'world_owned_storage_test.exe')['sha256']==ref(r/'build/desktop-msvc/Release/world_owned_storage_test.exe')['sha256']
h=b.parent/'n14-m06-k08-aggregate-r1'
commands=read(contract)['commands']
timings={}
for key,cmd in zip(['build','union','protocol','five','records','boundary','desktop'],commands):
 out=read(b/(key+'.outcome.json'))
 assert out['exit_code']==0
 timings[key]=out['seconds']
 if key in ['desktop','build']:
  assert out['command'][1:]==cmd.split()[1:]
  continue
 assert out['command']==[str(b/'world_owned_storage_test.exe'),cmd.split()[1],str(b/(key+'.json'))]
 raw=read(b/(key+'.json'))
 assert raw['status'].startswith('PASS') and 'exception' not in raw
 prior=read(h/(('raw' if key=='boundary' else key)+'.json'))
 if key=='union':
  live=raw.pop('live_domain')
  assert raw==prior
  sweep=raw['transient']['joined']
 else:
  assert raw['status']==prior['status']
  if key in ['protocol','five']:assert raw['cases'] and all(row['passed'] for row in raw['cases'])
interest,data,pending,light,indexed=live['coarse']
creation,handoff,entry,grid,scheduler,worker=live['terrain']
ordinary,io,output=[live[k] for k in ('ordinary','io','output')]
assert sum(live['terrain'])==data and sum(live['coarse'])==sweep[0]
assert handoff>=ordinary+io+output
parts=[interest+ordinary,pending+scheduler+output,indexed+io,
       handoff-ordinary-io-output+entry+grid+worker,creation,
       light+sum(sweep[1:6])+sweep[7],sweep[6]]
assert live['parts']==parts and sum(parts)==live['total']==sweep[-1]
assert (sum(parts)+1)*304<2**64
print('checked',parts,sum(parts))
refs=[ref(p) for p in [contract,h/'union.json',r/'src/World/Streaming/ColumnLiveDomain.h',r/'src/World/Streaming/ColumnSweepDomain.h',r/'src/Test/ColumnMetadataUnionFixture.h',r/'bin/Cubatarium.exe']]
refs.extend(ref(p) for p in sorted(b.iterdir()) if p.is_file() and p.name not in ['verification.json','postcommit-witness.json'])
v=dict(source_sha256=s['sha256'],live=live,seconds=timings,references=refs)
if (b/'verification.json').exists():assert v==read(b/'verification.json')
else:save(b/'verification.json',v)
