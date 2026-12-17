from pathlib import Path
import json,sys,hashlib,subprocess
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/n14-m07-release-r1'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_N14_M07_RELEASE_2026_12_12.json'


import ast,re
sys.path.insert(0,str(r/'tools'))
from engine_build_provenance import source_snapshot,validate_record
assert __debug__
pins={}
def pin(p):
 item=ref(p);pins[str(p)]=item
 return item
def get(p):
 pin(p);return read(p)
def checked(item):
 path=Path(item['path'])
 assert pin(path)['sha256']==item['sha256'],path
 return read(path)
def receipt(s):return get(next(d.glob('*'+s+'*.json')))
s=source_snapshot(r)
c=get(contract)
assert get(b/'registration.json')==dict(source=s,contract=ref(contract))
h=b.parent/'n14-m06-k08-aggregate-r1'
assert s==get(h/'registration.json')['source']
validate_record(get(h/'release-provenance.json'),s,r/'bin/Cubatarium.exe')
assert get(h/'final-witness.json')['head']==c['head']
for e in get(h/'verification.json')['references']:assert pin(Path(e['path']))==e
orig=checked(c['routes_parent'])['commands']
assert c['build']==orig['build'].split()
summary=get(b.parent/'m04-b07-final14-r1'/'summary.json')
markers=ast.literal_eval(next(x.strip()[8:] for x in (d/'readers/m04_b07_final14_run.py').read_text().splitlines() if x.strip().startswith('markers=')))
assert len(summary['rows'])==len(c['routes'])==len(orig['routes'])==14
data={};old={}
for n,cmd in {'build':c['build'],**c['routes']}.items():
 out=get(b/(n+'.outcome.json'))
 assert out['command']==cmd and out['exit_code']==0 and out['seconds']<1200
 if n=='build':continue
 i=int(n[1:]);expected=orig['routes'][i-1].split()
 assert Path(cmd[0]).name==expected[0] and pin(Path(cmd[0]))['sha256']==pin(b/expected[0])['sha256']
 if i<=6:
  assert cmd[1:-1]==expected[1:-1] and Path(cmd[-1])==b/(n+'.json')
  data[i]=get(Path(cmd[-1]));old[i]=checked(summary['rows'][i-1]['raw'])
  assert data[i]['status'].startswith('PASS') and 'exception' not in data[i]
 else:
  assert cmd[1:]==expected[1:] and (b/(n+'.stdout')).read_text().rstrip().endswith(markers[i-1])
assert data[1]==get(h/'birth.json') and data[4]==get(h/'retry.json')
assert data[2]==old[2] and data[3]==old[3]
layout=data[1]['layout_before_gate']
assert data[1]['admission']==dict(api_count=11,empty_next_bytes=608,node_overflow_rejected=True,producer_bytes=128,typed_kinds=28)
assert data[5]['parent_inline']==[layout['world_expected'],1616,64]
assert data[5]=={**old[5],'parent_inline':data[5]['parent_inline']}
root=data[6];prior=old[6]
assert root['objects']==layout['root_objects'] and root['coallocated']==layout['root_coallocated']
assert root['objects'][0]==20072 and root['coallocated'][0]==20088
prior['objects'][0]=20072;prior['coallocated'][0]=20088
prior['ordinary_cases'][0].update(selected_request=20088,whole_fixture_peak=108542)
assert root==prior and all(t['query_allocate0'] and t['weak_reserved_exact'] and t['construction_attempts']==t['refusal_prefixes'] for t in root['ordinary_cases'])
boundary=get(b/'boundary-contract.json')['cases']
assert len(boundary)==9
for n,spec in boundary.items():
 o=get(b/(n+'.outcome.json'))
 assert all(o[k]==v for k,v in spec.items()) and o['exit_code']==0 and o['seconds']<300
 before=checked(spec['prior']);after=get(b/(n+'.json'))
 assert 0<after['physical_seconds']<=10
 assert before=={**after,'physical_seconds':before['physical_seconds']}
k5=receipt('M06_K05_ACCEPTANCE');v=checked(k5['verification'])
a=b.parent/'n14-m06-k05-aggregate-r1'
base=get(a/'registration.json')['source']
assert base['sha256']==v['source_sha256']==k5['source_sha256']
files=base['files'];current=s['files']
delta=sorted(n for n in files.keys()|current.keys() if files.get(n)!=current.get(n))
def historic(n):
 raw=subprocess.check_output(['git','show','5883cdabe:'+n])
 for value in (raw,raw.replace(b'\n',b'\r\n')):
  if hashlib.sha256(value).hexdigest()==files[n]:return value
 raise AssertionError(n)
new={'BoundaryOwnerDomain','BoundarySpatialDomain','BoundaryProjection','ColumnSweepDomain'}
for n in delta:
 if n.startswith('src/Test/'):
  assert 'Native/' not in n and (n.endswith('Fixture.h') or n.endswith('WorldOwnedStorageTest.cpp'))
 elif n in files:
  raw=(r/n).read_bytes()
  assert re.sub(rb'  friend struct (BoundaryOwnerDomain|BoundarySpatialDomain|ColumnSweepDomain);\r?\n',b'',raw)==historic(n)
 else:assert n.startswith('src/World/Streaming/') and Path(n).stem in new
assert not subprocess.check_output(['git','diff','5883cdabe','HEAD','--','tools'])
for n in current:
 if not n.startswith('src/') or n.startswith('src/Test/') or Path(n).stem in new:continue
 if Path(n).suffix in ('.h','.cpp','.hpp','.inl'):
  assert not any((x+'.h').encode() in (r/n).read_bytes() for x in new),n
reconstructed=[]
for e in v['references']:
 path=Path(e['path'])
 if pin(path)['sha256']!=e['sha256']:
  n=path.relative_to(r).as_posix()
  assert n in delta and hashlib.sha256(historic(n)).hexdigest()==e['sha256']
  reconstructed.append(n)
assert len(v['shared'])==69 and len(v['desktop'])==3 and not v['shared'].keys() & v['desktop'].keys()
for row in v['desktop'].values():
 checked(row['probe'])
 assert row['wrapper']=='UNTESTED' and 'runtime' in row['components']
for item in v['shared'].values():checked(item)
assert v['layout']['world']==root['objects'][0]
m5=receipt('M05_COMMITTED_ACCEPTANCE')
proof=checked(m5['verification'])
assert proof['all_M05_gates_pass'] and proof['original_refusal_positions']==937 and proof['new_ingress_refusal_positions']==282
assert proof['record_node_bytes']==layout['node']==304 and proof['record_sentinel_bytes']==layout['sentinel']==304
envelope=get(b/'envelope.json')
assert get(b/'envelope.outcome.json')==dict(command=get(b/'envelope-contract.json')['command'],exit_code=0)
assert envelope['status'].startswith('PASS') and envelope['actual_frame_clear'] and envelope['next_frame_readmitted']
assert envelope['coordinator_inline_bytes']==696 and envelope['unique_coordinates']==14
assert len(envelope['refusal_results'])==envelope['original_cutoffs']==15
assert all(x['membership_preserved'] for x in envelope['refusal_results'])
assert all(t['passed'] for t in data[1]['cases'])
for path in b.iterdir():
 if path.is_file() and path.name not in ('final-verification.json','postcommit-witness.json','final-witness.json'):pin(path)
print('M07 Release14 boundary9 K08 affected28 native reuse72',len(pins),'refs',len(reconstructed),'historical')
if not (b/'final-verification.json').exists():
 save(b/'final-verification.json',dict(source_sha256=s['sha256'],references=list(pins.values()),delta=delta,reconstructed=reconstructed,layout=layout,original14=list(c['routes']),boundary=list(boundary),native_shared=list(v['shared']),native_desktop=v['desktop']))
