from pathlib import Path
import json,sys,hashlib,subprocess,os,time,shutil
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/j32-mapping-r1'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_J32_MAPPING_2026_12_12.json'
sys.path.insert(0,str(r/'tools'))
from engine_build_provenance import source_snapshot
spec=read(contract)
if not __debug__:raise RuntimeError('requires assertions')
def git(*args):return subprocess.check_output(['git',*args])
def check(item):
 path=Path(item['path'])
 actual=ref(path)
 assert actual['sha256']==item['sha256'] and actual['bytes']==item.get('size_bytes',item.get('bytes')),path
 return read(path)
def blob(head,path):
 return git('show',head+':'+Path(path).resolve().relative_to(r).as_posix()).replace(b'\r\n',b'\n')
assert read(b/'registration.json')==dict(contract=ref(contract),source=source_snapshot(r))
head=spec['head']
p=json.loads(blob(head,d/spec['files'][0]))
a=p['steps'][4]
l=a['live_domain_execution_contract']
c=check(spec['original'])
ids=[x['id'] for x in c['cases']]
assert l['contract']==spec['original'] and c['cases']==spec['cases']
assert len(set(ids))==len(ids)==32 and ids==l['completed_cases']+['J32']
assert [x['cases'] for x in c['steps']]==[ids[i:i+8] for i in range(0,32,8)]
assert a['id']=='A05' and l['whole_N_qualified'] and l['steps_complete']==3
nmap=check(l['P2_accepted_receipt'])['mapping']
assert [dict(id=x['id'],gate=x['gate']) for x in nmap]==c['cases'][8:16]
rows=[]
receipts={}
proofs={}
for j,case in enumerate(c['cases'][:-1],1):
 i=case['id']
 if j<=8 or 16<=j<=24:
  key='P1' if j<=8 else i
  rr=l[key+'_accepted_receipt']
  ww=l[key+'_required_committed_witness']
 elif j<=15:
  pair=nmap[j-9]['proof']
  rr,ww=pair['receipt'],pair['committed_witness']
 else:
  key=['J25_compose','J26_backing','J27_pressure','J28_lifecycle','J29_release','J30_desktop','J31_native'][j-25]
  rr=l[key+'_receipt']
  ww=l[key+'_witness']
 receipt=receipts[i]=check(rr)
 witness=read(Path(ww['path']))
 if 'sha256' in ww:check(ww)
 h=witness['head']
 assert witness['clean'] and witness['status'].startswith('PASS_COMMITTED') and receipt['status'].startswith('PASS'),i
 assert witness['receipt']['sha256']==rr['sha256'],i
 git('merge-base','--is-ancestor',h,head)
 assert blob(h,rr['path'])==Path(rr['path']).read_bytes().replace(b'\r\n',b'\n'),i
 if j<=8:
  assert receipt['cases']==witness['case_map'] and witness['actual_cells']==12
  row=receipt['cases'][j-1]
  assert row['id']==i and row['status']=='PASS' and row['evidence']
  check(receipt['independent_verification'])
 elif j<=15:assert h==pair['head']
 if j>=14:
  proofs[i]=check(receipt['verification'])
  assert witness['verification']['sha256']==receipt['verification']['sha256']
 if j>=25:
  assert receipt['gate']==case and witness[i+'_complete'] and witness['A05_cases_complete']==j
  assert proofs[i]['status']==receipt['status']
 rows.append(dict(**case,receipt=rr,witness=ref(Path(ww['path'])),head=h,status='PASS'))
assert l['P2_accepted_receipt']==l['N16_accepted_receipt'] and receipts['N16']['P2_complete']
assert l['P3_accepted_receipt']==l['R24_accepted_receipt'] and receipts['R24']['P3_complete']
assert [x['id'] for x in receipts['N14']['mapping'] if x['verdict']=='PASS']==['M%02d'%j for j in range(1,9)]
z=proofs['R17']
assert z['pricing']['layout_rejected'] and z['pricing']['unit']==304 and z['pricing']['total']==304*(z['n']+1)
assert proofs['R18']==proofs['R19'] and proofs['R18']['pressure']['accepted']==1024 and proofs['R19']['pressure']['refused']>0
assert proofs['R20']==proofs['R21'] and proofs['R21']['report']['early_removals']>0
assert proofs['R22']['summary']['layout']['world_record_node_bytes']==304
for i in ['R23','R24']:assert 'terrain_save_failure' in proofs[i]['passed']
for i in ['J25','J26']:
 for x in receipts[i]['results']:
  assert x['first']['actual']<=x['first']['bound']
  if x['name'] in ('gpu7','cpu0'):
   assert x['retry'] is None and (x['requests'],x['refusals'],x['passes'])==(0,1,1)
  else:
   assert (x['requests'],x['refusals'])==(1,0) and x['retry']['actual']<=x['retry']['bound']
 assert [x['name'] for x in receipts[i]['results']]==['gpu','cpu','gpu7','cpu0']
assert [x['refusals'] for x in receipts['J26']['results']]==[0,0,1,1]
back=receipts['J26']['backing']
assert back['status']=='PASS_DEFERRED_BACKING' and back['projection'][:4]==[256,256,512,513]
assert receipts['J27']['result']['builds']==257 and receipts['J27']['result']['dirty']==0
assert [receipts['J28']['result'][k] for k in ['cpu_replacements','packed_replacements']]==[4,9]
reg=receipts['J29']['result']
assert [reg[k] for k in ['targets','tests','routes','reports']]==[22,25,77,66] and reg['layout']['node']==304
assert receipts['J30']['result']['executable']==ref(r/'bin/Cubatarium.exe')
reader=Path(receipts['J31']['reader']['path'])
assert ref(reader)==receipts['J31']['reader']
subprocess.run([sys.executable,'-B',str(reader)],timeout=100,check=True)
rows.append(dict(**c['cases'][-1],status='REQUIRES_COMMITTED_WITNESS'))
v=dict(status='PASS_J32_MAPPING_REQUIRES_COMMITTED_WITNESS',contract=ref(contract),mapping=rows,result=dict(phase_counts=[8,8,8,8],record_example=z['n'],record_bytes=z['pricing']['total'],release=receipts['J30']['result']['executable'],native=receipts['J31']['result']))
out=b/'verification.json'
if out.exists():assert read(out)==v
else:save(out,v)
print(v['status'])
