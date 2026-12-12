from pathlib import Path
import json,sys,hashlib,subprocess
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/n14-m08-aggregate-r1'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_N14_M08_AGGREGATE_2026_12_12.json'

import copy
assert __debug__
sys.path.insert(0,str(r/'tools'))
from engine_build_provenance import source_snapshot
pins={}
def get(path):
 path=path.resolve()
 pins[str(path)]=ref(path)
 return read(path)
def check(item):
 path=Path(item['path']).resolve()
 value=get(path)
 assert pins[str(path)]['sha256']==item['sha256'],path
 return value
c=get(contract)
h=b.parent/'n14-m07-release-r1'
source=source_snapshot(r)
assert check(c['parent'])['cases']==c['cases']
rows=check(c['parent'])['cases']
assert [x['id'] for x in rows]==[f'M{i:02}' for i in range(1,9)]
proof=[check(x) for x in c['inputs']]
assert len(proof)==7 and all(z['status'].startswith('PASS') for z in proof)
for item in c['inputs']:
 name=Path(item['path']).resolve().relative_to(r).as_posix()
 assert json.loads(subprocess.check_output(['git','show',c['head']+':'+name]).decode('utf-8-sig'))==read(r/name)
w=get(h/'postcommit-witness.json')
v=check(proof[6]['verification'])
assert w['head']==c['head'] and w['clean'] and w['M07_complete'] and w['verified']==len(v['references'])
for e in v['references']:assert ref(Path(e['path']))==e
assert len(v['original14'])==14 and len(v['boundary'])==9
assert len(set(v['native_shared'])|set(v['native_desktop']))==72
controls=[]
for i,item in enumerate(c['witnesses']):
 z=proof[i];witness=get(Path(item['path']))
 assert witness['status']==item['status'] and witness['clean'] and witness['unchanged_tested_source']
 assert witness['source_sha256']==z['source_sha256'] and check(witness['receipt'])==z
 assert len(z['groups'])==8 and check(z['independent_verification'])
 failures=z.get('genuine_omission_controls') or {'only':z['genuine_omission_control']}
 restores=z.get('exact_restorations') or {'only':z['exact_restoration']}
 assert failures.keys()==restores.keys()
 for name,entry in failures.items():
  fail=check(entry);restore=check(restores[name]);raw=check(fail['raw'])
  assert fail['status']=='PASS_EXPECTED_SOURCE_OMISSION' and fail['exit_code']==1 and not fail['hang_killed']
  assert raw['status']=='FAIL' and raw['exception']==['actual resident retention guard boundary','actual visible metadata guard boundary','actual retry sample guard boundary'][i]
  assert fail['source_before']==fail['source_after'] and fail['source_before']['sha256']!=z['source_sha256']
  assert restore['status']=='PASS_EXACT_SOURCE_RESTORATION' and restore['source_unchanged']
  controls.append(dict(case=rows[i]['id'],name=name,expected=raw['exception'],restored=restore['source']['sha256'],original=z['source_sha256']))
 current=get(h/f'U{i+2:02}.json')
 assert len(current['cases'])==[7,6,6][i] and all(x['passed'] for x in current['cases'])
four=check(proof[3]['verification'])
w4=check(proof[3]['committed_witness'])
assert w4['status']=='PASS_COMMITTED_ORIGINAL_M04_B08_PREACCEPTANCE_WITNESS' and check(w4['verification'])==four
assert proof[3]['M04_complete'] and [x['case'] for x in four['gates']]==[f'B{i:02}' for i in range(1,9)]
assert all(x['status'].startswith('PASS') for x in four['gates']) and all(x['rejected'] for x in four['negative_reader_controls'])
for group in four['accepted_proofs']:
 for key in ('receipt','verification','witness'):check(group[key])
five=check(proof[4]['verification'])
assert five['all_M05_gates_pass'] and five['lifecycle_classes']==9 and five['lifecycle_physical_cases']==22
assert [x['id'] for x in five['cases']]==[f'C{i:02}' for i in range(1,9)]
w5=get(Path(proof[4]['required_committed_witness']))
assert w5['status']=='PASS_COMMITTED_ORIGINAL_M05_C01_C08_WITNESS' and check(w5['receipt'])==proof[4] and check(w5['verification'])==five
assert proof[4]['M05_complete'] and proof[4]['C08_complete']
for case in five['cases']:
 assert case['verdict']==('PASS_PRECOMMIT_REQUIRES_RECEIPT_AUTHORITY_COMMIT_WITNESS' if case['id']=='C08' else 'PASS')
 if 'receipt' in case:check(case['receipt'])
boundary=check(get(next(d.glob('*M05_C06_COMMITTED_ACCEPTANCE*.json')))['verification'])
assert boundary['source_restored_exactly'] and 'unexpected omission PASS' in boundary['negative_controls']
assert (five['original_refusal_positions'],five['new_ingress_refusal_positions'])==(937,282)
six=check(proof[5]['result'])
assert check(proof[5]['committed_witness'])['K08_verified'] and proof[5]['M06_complete']
assert list(six['mapping'])==[f'K{i:02}' for i in range(1,9)]
for case in list(six['mapping'].values())[:7]:check(case['receipt'])
k8=six['mapping']['K08']
assert k8['omission']['exit_code']==1 and k8['omission']['result']['missing']==251
assert k8['restoration']['exit_code']==0 and k8['restoration']['result']['total']==566315
assert proof[6]['source_sha256']==proof[5]['source_sha256']==source['sha256']
assert (v['layout']['node'],v['layout']['sentinel'],v['layout']['fixed_source'])==(304,304,344)
assert (five['record_payload_bytes'],five['record_node_bytes'],five['record_sentinel_bytes'])==(240,304,304)
mapping=[dict(**row,receipt=entry,verdict='PASS') for row,entry in zip(rows,c['inputs']+[ref(contract)])]
facts=dict(mapping=mapping,controls=controls,source=v['source_sha256'],price=four['current_fixed_prices']['node'])
def valid(x):
 return (x['mapping']==mapping and len(x['controls'])==4 and all(t['original']==t['restored'] for t in x['controls'])
         and x['price']==304 and x['source']==source['sha256'])
assert valid(facts)
for key in ('mapping','controls','price','source'):
 mutant=copy.deepcopy(facts)
 if key=='mapping':mutant[key].pop(2)
 elif key=='controls':mutant[key][0]['restored']='missing'
 else:mutant[key]=None
 assert not valid(mutant)
result=dict(**facts,references=list(pins.values()),negative_checks=['missing M03','wrong restoration','wrong node price','stale source'],M07_refs=len(v['references']))
if (b/'verification.json').exists():assert read(b/'verification.json')==result
else:save(b/'verification.json',result)
print('M08 original8',len(pins),'refs',len(controls),'expected omissions and restorations, K08 and boundary controls verified')
