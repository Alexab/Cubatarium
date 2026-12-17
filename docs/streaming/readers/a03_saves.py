from pathlib import Path
import json,sys,hashlib,subprocess,os,time,shutil
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/a03-saves-r1'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_A03_SAVES_2026_12_13.json'
sys.path.insert(0,str(r/'tools'))
from engine_build_provenance import source_snapshot
spec=read(contract)
if not __debug__:raise RuntimeError('requires assertions')
from engine_build_provenance import validate_record
from engine_smoke_run import world_fingerprint
def state():
 return dict(source=source_snapshot(r),config=ref(r/'bin/config.json'),source_world_sha256=world_fingerprint(r/spec['world']))
reg=dict(contract=ref(contract),**state())
assert reg['config']==spec['config'] and reg['source_world_sha256']==spec['source_world_sha256']
assert read(b/'registration.json')==reg
prior=Path(spec['prior']['path'])
assert ref(prior)==spec['prior'] and read(prior)['head']==spec['head']
assert read(prior)['status']=='PASS_COMMITTED_A03_MESH'
refs=[ref(b/'registration.json'),ref(b/'release-provenance.json')]
record=read(b/'release-provenance.json')
assert record==read(r/'build/desktop-msvc/release-provenance.json')
validate_record(record,reg['source'],r/'bin/Cubatarium.exe')
assert record['git_sha']==spec['head'] and record['command']==spec['expected'].split()
times={}
reports={}
for name in spec['commands']:
 outcome=b/(name+'.outcome.json')
 q=read(outcome)
 assert q['command']==spec['commands'][name] and 0<q['seconds']<=spec['timeout_seconds'][name]
 for k in ['source','config','source_world_sha256']:assert q[k]==reg[k]
 if name=='desktop':assert q['exit_code']==0 and 'Release provenance:' in (b/'desktop.log').read_text(errors='replace')
 if name!='lease':assert q['exit_code']==0,name
 if name in ('catalog-worker-sources','terrain-save-admission-source'):
  path=b/(name+'.json')
  j=read(path)
  refs.append(ref(path))
  if name=='catalog-worker-sources':
   assert j['status']=='PASS' and j['counts']['worlds']==2 and not j['counts']['whole_domain']
   s=j['saves']
   assert s['persistence']==2 and s['receipt_limit']==512 and 1<=s['sessions']<=2
   assert s['slots']==514+s['sessions']
   reports[name]=s
  else:
   assert j['status']=='PASS_SCOPED_N11_II_I05_SAVE_ADMISSION'
   assert all(j[k] for k in ('actual_write_failure_and_quiet_retry','edited_stamp_preserved','foreign_ingress_and_folder_epoch_rejected','world_retirement_rejected','strong_owner_counts_unchanged','model_guards'))
   assert j['source_query_requests']==0 and j['pressure']['physical_writes']==256 and j['ready']['ready_acks']==256
   assert j['consumed']['physical_writes']==0 and j['reused']['batches']==1
   for key,n in [('pressure',128),('ready',128),('consumed',256),('reused',256),('failure',1),('retried',1),('geometry',1),('returned',1)]:
    s=j[key]
    assert s['receipts']==s['receipt_catalogs']==n and s['receipt_limit']==256 and s['save_slots']==257+s['sessions']
   life=j['catalog_lifecycle']
   assert life['before']['signatures']==1
   for key,count,held in [('before',0,0),('scanned',1,1),('cancelled',1,1),('reset',1,0)]:
    s=life[key]
    assert s['save_slots']==257+count and s['sessions']==count and s['session_catalogs']==held
   reports[name]={k:{i:v[i] for i in ('sessions','session_catalogs','signatures','save_slots')} for k,v in life.items()}
 times[name]=q['seconds']
 refs.extend([ref(outcome),ref(b/(name+'.log'))])
root=b/'lease'
smoke=root/'smoke-verdict.json'
v=read(smoke)
assert (v['status'],q['exit_code']) in [('PASS',0),('UNTESTED',2)]
components=v['components']
for k in 'runtime startup observation normal_shutdown generation_shutdown build_provenance'.split():
 assert components[k]['status']=='PASS',k
assert components['runtime']['exit_code']==0 and components['build_provenance']['record_sha256']==refs[1]['sha256']
assert {k for k,x in components.items() if x['status']=='UNTESTED'} <= {'route','inspection','visual','fixture_opaque_depth','performance'}
assert all(x['status'] in ('PASS','UNTESTED') for x in components.values())
refs.extend(ref(x) for x in [smoke,root/'flight_sim_report.json'])
assert spec['env']=={'CUBA_CATALOG_ROOT_SOURCE':str(b/'roots')}
phases={}
for phase in ('menu','in-game'):
 path=b/'roots'/(phase+'.json')
 a=read(path)
 refs.append(ref(path))
 assert a['entrypoint']=='flight' and a['phase']==phase
 assert a['valid'] and a['stable'] and a['launcher'] and a['joined']
 assert a['worlds']==a['member_worlds']>0 and a['resources']==a['member_resources']>=6
 assert a['catalogs']>0 and not a['whole_supported']
 if phase=='in-game':assert a['active']==3 and a['workers']>0
 assert a['controls']==dict.fromkeys('builtin active_once missing_rejected wrong_rejected ambiguous_rejected mismatch_rejected retained_once released'.split(),True)
 t=a['threads']
 assert t['checks']==dict.fromkeys('nested worker overlap retired joined changed missing detached overflow uncovered partial'.split(),True)
 assert t['callers']==1 and t['workers']==a['workers']+t['extra'] and t['extra']>=0
 n=t['callers']+t['workers']
 assert t['readers']==7*n and t['pins']==4*n and t['names']==n
 assert t['copies']==4*a['worlds']+6*n+2*t['shared']+2*(3*t['coop']+t['locals'])
 assert len(t['weak_sizes'])==6 and min(t['weak_sizes'])>0 and t['weak_bytes']==n*sum(t['weak_sizes'])
 light=a['lighting']
 assert light['memos']==a['worlds']
 assert 0<=light['weak_entries']<=light['weak_limit']==2*light['fields']+1024*a['worlds']
 if phase=='in-game':assert light['fields']>0
 m=a['mesh']
 assert m['caches']==a['worlds']
 assert 0<=m['memo_proofs']<=m['memo_inputs']<=16384*m['caches']
 assert m['proofs']==m['memo_proofs']+m['published']
 assert m['references']>=m['cache_leases']+m['backend_leases']
 assert m['captures']<=m['capture_max']==512*m['caches']
 assert m['awaiting']<=m['awaiting_max']==32*m['caches'] and m['awaiting_bytes']<=33554432*m['caches']
 assert m['pending']<=m['pending_max']==m['gpu_limit']//m['gpu_minimum']
 assert m['gpu_minimum']>0 and m['snapshot_limit'] and m['result_limit']
 expected=2*light['fields']+a['worlds']+m['geometry']+m['memo_inputs']+m['light']+m['proofs']+m['capture_max']
 expected+=2*(m['cache_leases']+m['backend_leases']+m['awaiting_max']+m['pending_max'])
 assert light['publication_slots']==expected
 s=a['saves']
 assert s['persistence']==a['worlds'] and s['receipt_limit']==256*a['worlds']
 assert 0<=s['sessions']<=a['worlds'] and s['slots']==257*a['worlds']+s['sessions']
 phases[phase]=a
result=dict(reports=reports,unit_exe=ref(r/spec['commands']['catalog-worker-sources'][0]),times=times,executable=ref(r/'bin/Cubatarium.exe'),source=reg['source']['sha256'],smoke=v['status'],untested=[k for k,x in components.items() if x['status']=='UNTESTED'],phases=phases)
v=dict(status='PASS_A03_SAVES',result=result,refs=refs)
out=b/'verification.json'
if out.exists():assert read(out)==v
else:save(out,v)
print(v['status'],times)
