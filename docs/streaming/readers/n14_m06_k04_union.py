"""Check K04.6-8 retry phase union on the frozen Release sources."""
from pathlib import Path
import json,sys,hashlib,subprocess
r=Path(__file__).resolve().parents[3]
d=r/'docs/streaming'
b=Path(sys.argv[1]).resolve()
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_M06_K04_UNION_2026_12_12.json'
sys.path.insert(0,str(r/'tools'))
from engine_build_provenance import source_snapshot,validate_record
source=read(b/'registration.json')['source']
assert source_snapshot(r)==source
assert read(b/'unit-build.outcome.json')['exit_code']==0
x=read(b/'execution.json')
assert x['source_sha256']==source['sha256'] and x['source_frozen'] and len(x['unit_routes'])==17
validate_record(read(b/'release-provenance.json'),source,b/'tested-Cubatarium.exe')
refs=[ref(b/name) for name in ['unit-build.outcome.json','unit-build.stdout','execution.json','registration.json','tested-Cubatarium.exe','tested-world_owned_storage_test.exe','release-provenance.json','desktop.outcome.json','execute.py']]
assert refs[5]['sha256']==x['unit_exe_sha256']
for route in x['unit_routes']:
 status=read(b/(route+'.json'))['status']
 assert status.startswith('PASS'),(route,status)
 assert read(b/(route+'.outcome.json'))['exit_code']==0
 refs.extend(ref(b/(route+s)) for s in ['.json','.outcome.json','.stderr','.stdout'])
a=read(b/'admission.json')
assert a['layout']==dict(admission=168,spec=272,snapshot=1152,result=912,world=20072),a['layout']
t=a['transport']
assert t['overflow_targets']==18 and t['completed_targets']==9 and t['reads']<=t['read_bound'] and t['retired']==1 and t['unsupported_preserved'] and t['queries']==8 and not t['allocations']
assert a['returned_transfer_observation']['world_requests']==1
assert read(b/'capture.json')['captures']==30
for name in ['lifecycle','pressure','retirement','domain']:
 assert read(b/(name+'.outcome.json'))['exit_code']==0
 refs.extend(ref(b/(name+suffix)) for suffix in ['.outcome.json','.stderr','.stdout'])
refs.append(ref(b/'async_relight_lifecycle_test.exe'))
line=next(l for l in (b/'lifecycle.stdout').read_text().splitlines() if l.startswith('relight_worker_inputs'))
assert line=='relight_worker_inputs cancelled=3 overlap=6 retired=0 totals_bytes=96 slot_input_bytes=80 PASS',line
assert read(contract)['head']==subprocess.check_output(['git','rev-parse','HEAD'],text=True).strip()
for e in read(contract)['preimages']:
 p=Path(e['path'])
 old=subprocess.check_output(['git','show','HEAD:'+p.relative_to(r).as_posix()])
 assert e['sha256'] in [hashlib.sha256(raw).hexdigest() for raw in [old,old.replace(b'\n',b'\r\n')]]
 refs.append(ref(p))
 diff=subprocess.check_output(['git','diff','--unified=0','HEAD','--',str(p)])
 assert not any(row.startswith(b'-') and not row.startswith(b'--- ') for row in diff.splitlines()),p
 if p.name not in ['WorldStreaming.cpp','WorldStreaming.h','ColumnMetadataUnionFixture.h']:
  assert ref(p)==e
refs.extend([ref(r/'src/World/Streaming/ColumnRetryProducerBound.h'),ref(Path(__file__)),ref(contract)])
report=read(b/'retry.json')
assert [g['id'] for g in report['cases'] if g['passed']]==['R0'+str(i) for i in range(1,7)]
assert all(report['boundary_checks'])
lease=report['lease_bound']
assert lease==dict(air=1,samples=2,targets=4,protected=[1,2],owners=48,
                  empty_owners=3,allocation_attempts=0,through_frames=[2,5,3],passed=True),lease
assert '100% tests passed, 0 tests failed out of 1' in (b/'ctest.stdout').read_text(encoding='utf-8-sig')
refs.append(ref(b/'ctest.stdout'))
assert read(b/'desktop.outcome.json')['exit_code']==0
assert x['status']=='PASS_FROZEN_RELEASE_K04_6_UNION'
original=d/'S4_02_M06_K04_EXECUTION_CONTRACT_2026_12_12.json'
refs.append(ref(original))
assert [g['id'] for g in read(original)['cases']]==['K04.'+str(i) for i in range(1,9)]
evidence={}
for number,part in enumerate(['SOURCE_MAP','INPUT_ENVELOPE','REQUEST_PROVENANCE','AGGREGATE','LEASES'],1):
 p=d/('S4_02_M06_K04_'+part+'_ACCEPTANCE_2026_12_12.json')
 previous=read(p)
 assert previous['status'].startswith('PASS_K04_'+str(number)+'_')
 v=previous['verification']
 assert ref(Path(v['path']))==v
 refs.extend([ref(p),v])
 evidence['K04.'+str(number)]=ref(p)
captures=read(b/'capture.json')['cases']
assert len(captures)==30
for case in captures:
 targets,halo,sky=case['actual']
 goal,local,all_reads=case['upper']
 assert targets<=goal and halo<=local and halo+sky<=all_reads and not case['query_attempts']
roots,limits,generic,chain=a['cases']
assert roots['roots']==3 and roots['context_controls']==5
assert limits['retained_generic']==97 and limits['retained_world']==96
assert generic['generic_builder_modes']==3 and generic['public_append_modes']==2
assert chain['job_ids']==[2,3,4] and chain['same_payload'] and chain['builder_epoch_advanced']
owners=a['owner_inputs']
assert not owners['allocations'] and owners['builder_bytes']==3144 and owners['queue_bytes']==152
states={s['phase']:(s['requests'],s['targets'],s['ready']) for s in owners['states']}
assert states['discarded']==states['suspended debt transfer']==(96,864,0)
assert states['returned']==states['suspended']==(1,9,0)
assert states['overflow and completed']==states['overflow splice']==(2,27,9)
assert states['completion delivered']==(1,18,0) and states['drained']==(0,0,0)
u=read(b/'union.json')
assert sorted(g['id'] for g in u['cases'] if g['passed'])==['U0'+str(i) for i in range(1,7)]
joined=u['retry_union']
assert joined['passed'] and joined['resident'] and joined['owners']&4 and joined['metadata']
assert joined['held_mask']==32 and joined['samples']==1 and joined['phase_targets']==(1+1)*(1+4)
assert joined['slots']==96+1 and joined['full_positions']==96*(1+4)
assert joined['queries']==8 and not joined['allocations']
assert report['cases'][2]['detail']['real_world_install']
assert report['cases'][3]['detail']['joined_exact_requests']==4
assert report['cases'][4]['detail']['first_expired_frame']==4
assert report['cases'][5]['detail']['real_quiesce_resume_clear']
assert len(set(x['unit_routes']))==17
assert {read(b/(route+'.outcome.json'))['command'][1] for route in x['unit_routes']}=={
 flag for name,flag in __import__('ast').literal_eval(next(c for c in read(contract)['commands'] if c.startswith('routes='))[7:])}
evidence.update({'K04.6':ref(b/'union.json'),'K04.7':ref(b/'execution.json'),'K04.8':ref(Path(__file__))})
save(b/'verification.json',dict(references=refs,source_sha256=source['sha256'],routes=x['unit_routes'],physical=line,layout=a['layout'],leases=lease,union=joined,evidence=evidence))
print('verified',len(refs),joined)
