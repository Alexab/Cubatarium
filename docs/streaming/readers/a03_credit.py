from pathlib import Path
import json,sys,hashlib,subprocess,os,time,shutil
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/a03-credit-r1'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_A03_CREDIT_2026_12_13.json'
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
assert read(prior)['status']=='PASS_COMMITTED_A03_NAMES'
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
 if name not in ('desktop','units','lease'):
  path=b/(name+'.json')
  refs.append(ref(path))
  j=read(path)
  reports[name]=j
 times[name]=q['seconds']
 refs.extend([ref(outcome),ref(b/(name+'.log'))])
retry=d/'S4_02_A03_CREDIT_FLOW_2026_12_13.json'
correction=read(retry)
assert correction['prior']==ref(contract)
for old in correction['previous']:assert ref(Path(old['path']))==old
assert q['exit_code']==2 and not read(b/'lease/terrain-save-probe/report.json')['flow_only']
root=b/'flow'
expected=spec['commands']['lease']+['--flow-only']
expected[expected.index('--artifacts')+1]=str(root)
q=read(b/'flow.outcome.json')
assert q['command']==correction['command']==expected
assert 0<q['seconds']<=correction['timeout_seconds']==spec['timeout_seconds']['lease']
for k in ['source','config','source_world_sha256']:assert q[k]==reg[k]
times['flow']=q['seconds']
refs.extend([ref(retry),ref(b/'flow.outcome.json'),ref(b/'flow.log'),*correction['previous']])
smoke=root/'smoke-verdict.json'
v=read(smoke)
assert (v['status'],q['exit_code']) in [('PASS',0),('UNTESTED',2)]
components=v['components']
for k in 'runtime startup observation normal_shutdown generation_shutdown build_provenance terrain_save_failure save_error_ui'.split():
 assert components[k]['status']=='PASS',k
assert components['runtime']['exit_code']==0 and components['build_provenance']['record_sha256']==refs[1]['sha256']
assert {k for k,x in components.items() if x['status']=='UNTESTED'} <= {'route','inspection','visual','fixture_opaque_depth','performance'}
assert all(x['status'] in ('PASS','UNTESTED') for x in components.values())
refs.extend(ref(x) for x in [smoke,root/'flight_sim_report.json'])

assert spec['env']=={'CUBA_FLIGHT_QA_FLOW_ONLY':'1'}
terrain=root/'terrain-save-probe/report.json'
refs.append(ref(terrain))
native=read(terrain)
assert native['status']=='PASS' and native['flow_only'] and native['variant']=='flat_publication'
g=native['generation_settings_bytes']
assert g['copy_boundary_cases']==16 and g['base_budget']==16777216 and g['final_charge']==0
assert all(g[k] is True for k in 'worker_exact canonical_capacity_charge caller_spare_capacity_ignored refusal_before_copy refusal_without_owner same_snapshot_merge cancelled_worker_holds_charge normal_producer_readmission actual_successor normal_reset_releases one_oversized_request_floor oversized_reentry'.split())
assert g['worker_text_bytes']==8208+39+80+112
charge=g['fixed_charge']+2*g['worker_text_bytes']
assert g['snapshots_created']==g['accepted_before_byte_refusal']==g['base_budget']//charge
assert g['charged_before']==charge*g['snapshots_created']<=g['normal_peak_charge']<=g['base_budget']<g['oversized_limit']
j=reports['names']
assert j['status']=='PASS' and j['ordinary_exact'] and j['aggregate_retired'] and j['large_threshold']==4096 and j['large_slack']==39
j=reports['coop']
assert j['status']=='PASS' and j['completed_results']==j['queued_requests']==8 and not j['completed_catalog_payloads'] and not j['cancelled_payloads']
j=reports['queued']
assert j['status']=='PASS' and j['completed']==4 and j['cancel_retired'] and j['pair']==j['expected']>j['after_pair']
j=reports['buffer']
assert j['status']=='PASS' and not j['retired_live_bytes'] and j['controlled_refusal_attempts']>0
j=reports['scheduler']
assert j['status']=='PASS_SCOPED_N10_II_G05_G06_SOURCE_AND_OWNER_LIMITS' and not j['failures'] and all(j['boundary_checks'])
assert sorted(c['id'] for c in j['checks'] if c['passed'])==[f'G0{i}.{k}' for i in (5,6) for k in range(1,5)]
assert j['released']['settings']==0
result=dict(settings=g,checks=[c['id'] for c in j['checks']],unit=ref(r/spec['commands']['scheduler'][0]),names=ref(r/spec['commands']['names'][0]),times=times,executable=ref(r/'bin/Cubatarium.exe'),source=reg['source']['sha256'],smoke=v['status'],untested=[k for k,x in components.items() if x['status']=='UNTESTED'])
v=dict(status='PASS_A03_CREDIT',result=result,refs=refs)
out=b/'verification.json'
if out.exists():assert read(out)==v
else:save(out,v)
print(v['status'],times)
