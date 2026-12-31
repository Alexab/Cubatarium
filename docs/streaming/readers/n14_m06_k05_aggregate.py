from pathlib import Path
import json,sys,hashlib,subprocess
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/n14-m06-k05-aggregate-r1'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_M06_K05_AGGREGATE_2026_12_12.json'


import runpy,re
sys.path.insert(0,str(r/'tools'))
from engine_build_provenance import source_snapshot,validate_record
from engine_smoke_run import world_fingerprint
assert __debug__
refs={}
def pin(p):
    z=ref(p)
    refs[z['path']]=z
    return z
def get(p):
    pin(p)
    return read(p)
def link(e):
    p=Path(e['path'])
    assert pin(p)==e,p
    return read(p)
def reader(name):
    p=d/'readers'/(name+'.py')
    pin(p)
    return runpy.run_path(str(p))
pin(Path(__file__))
c=get(contract)
h=b.parent
v,w=map(link,c['inputs'])
assert w['head']==c['head'] and w['K05_2_complete'] and w['verified']==len(v['references'])
for e in v['references']:
    assert pin(Path(e['path']))==e
prev=h/'n14-m06-k05-syncworld-r1'
a=get(prev/'verification.json')
s=source_snapshot(r)
assert s['sha256']==v['source_sha256']==a['source_sha256']
assert len(v['kinds'])==28 and len(v['apis'])==11 and v['direct_only']==['Visual']
assert sorted(k for t in v['apis'].values() for k in t['kinds'])==sorted(v['kinds'])
for k,t in v['kinds'].items():
    assert t['sites']==a['bindings'][k] and t['local_input'] and k in v['apis'][t['api']]['kinds']
m=get(d/'S4_02_M04_COMMITTED_ACCEPTANCE_2026_12_11.json')
assert m['M04_complete'] and len(m['completed_M04_cases'])==8
for name in ['verification','committed_witness']:
    link(m[name])
def route(name):
    p=prev/(name+'.json')
    assert str(p) in refs,p
    return get(p)
for name,n in [('marker',5),('records',9),('context',8),('provenance',3),('deferred',4),('flow',19),('birth',5)]:
    obj=route(name)
    assert len(obj['cases'])==n and all(t['passed'] for t in obj['cases']),name
layout=route('records')['layout']
assert [layout[k] for k in ['record','observed_node','observed_sentinel','world','fixed_source']]==[240,304,304,20072,344]
assert a['layout']['world_coallocated_bytes']==20088 and not a['layout']['new_per_record_fields']
marker=[t['detail'] for t in route('marker')['cases']]
assert marker[0]['refused_allocations']==8 and marker[0]['four_kind_entry_upper']==4
assert marker[2]['actual_marker_mask']==15 and marker[2]['individual_last_bit_retirement']
assert marker[3]['bounded_completed'] and marker[3]['actual_clear_restores_empty']
assert a['pressure']['partial_only_transferred_kinds_cleared'] and a['pressure']['all4_transferred']
totals={}
for name,base in [('flow',route('flow')['cases']),('world',route('writers')['scenarios'])]:
    totals[name]=0
    for i,case in enumerate(base):
        for j in range(case['baseline_requests']):
            x=route(f'prefixes/{name}-{i}-{j}')
            if name=='world':
                assert x['checked_rows_passed'] and x['allocation_prefixes']==1 and x['failed_prefixes']==0
                t=x['scenarios'][0]['prefixes'][0]
                assert t['retained_data_and_intent'] and t['same_input_retry_complete'] and t['passed']
            else:
                t=x['refusal']
                assert x['case_name']==case['case_name'] and t['accepted_owner_and_data_preserved']
                assert x['passed'] and x['same_input_retry_complete'] and x['data_preserved']
            assert t['prefix']==j and t['ordinary_refusals']==1+int(name=='flow' and (i,j) in {(14,0),(14,1),(18,0)})
            totals[name]+=1
assert totals==dict(flow=40,world=81)
reg=get(b/'registration.json')
record=get(b/'release-provenance.json')
assert s==reg['source'] and pin(Path(reg['driver']['path']))==reg['driver']
validate_record(record,s,r/'bin/Cubatarium.exe')
validate_record(record,s,b/'tested-Cubatarium.exe')
assert ref(r/'bin/config.json')['sha256']==c['original_config_sha256']
assert world_fingerprint(r/c['world'])==c['source_world_sha256'] and not (r/'bin/.engine-smoke.lock').exists()
desktop=get(b/'full-flat.json')
assert [x['id'] for x in desktop]==c['native_current']
orig=reader('b05_native57_verify')['evaluate']
orig.__globals__['B']=b
for row,spec in zip(desktop,reg['selected_cases']):
    orig(row,spec,record)
o=get(b/'o37.json')
fun=reader('b05_native15_verify')['assess']
fun.__globals__['BASE']=b
fun(o,record)
assert o['case']==c['o37']
verdicts={}
for row in [*desktop,o]:
    process=link(row['process'])
    assert not process['timeout'] and process['exit_code']==2 and process['seconds']<=360
    for key in ['stdout','stderr']:
        assert pin(Path(process[key]['path']))==process[key]
    assert link(row['restoration'])['status']=='PASS'
    smoke,probe,route_info=map(link,row['artifacts'])
    assert smoke['status']=='UNTESTED' and all(t['status']=='PASS' for t in row['mandatory_components'].values())
    verdicts[row.get('id',c['o37'])]=dict(wrapper=smoke['status'],components=list(row['mandatory_components']),profile=row['profile'],probe=row['artifacts'][1])

spec=get(d/'S4_02_M06_K05_SHARED_2026_12_12.json')
prior=link(spec['prior'])
coordinator=link(spec['coordinator'])
origsource=get(h/'n14-m05-c07-frozen-r1/registration.json')['source']
assert prior['source_sha256']==coordinator['source_sha256']==origsource['sha256']
wrappers={k for k in s['files'].keys()|origsource['files'].keys() if k.startswith(('src/Test/Native/','src/App/Platform/'))}
assert wrappers and all(s['files'][k]==origsource['files'][k] for k in wrappers)
assert prior['native_pending_rows']==0 and len(prior['qualified'])==55
pin(d/'readers/n14_m06_k05_shared.py')
args=reader('n14_m05_c07_remaining55_run')['arguments']
physical=reader('n14_m05_c07_remaining55_verify')['physical']
logs=reader('n14_m05_c04_physical_ingress_verify')['logs']
coverage=reader('n14_m05_c04_current_baseline_verify')['coverage']
recovery=reader('n14_m05_c07_coordinator15_verify')['recovery']
cases={t['id']:t for t in get(d/'S4_02_M05_C07_COORDINATOR15_DISPOSITIONS_2026_12_12.json')['rows']}
exe=prev/'tested-world_owned_storage_test.exe'
assert str(exe) in refs
def shared(key,flags,cpu):
    folder=b/'shared'/key
    raw=folder/'raw.json'
    outcome=get(folder/'outcome.json')
    assert outcome['command']==[str(exe),*flags,str(raw)] and outcome['force_cpu']==cpu and outcome['exit_code']==0
    for name in ['stdout','stderr']:
        assert pin(Path(outcome[name]['path']))==outcome[name]
    return raw,outcome
def gl_match(gl,old):
    assert gl['probed'] and (gl['version'],gl['renderer'])==(old['version'],old['renderer'])
joined={}
for q in prior['qualified']:
    key=q['id']
    t=cases[key]
    if key in spec['reuse_flat_planner']:
        assert t['profile']=='flat' and t['family']=='g04'
        path=prev/('cpu-planner-flat-'+t['selector'].removeprefix('planner-')+'.json')
        assert dict(command=[str(exe),*args(t),str(path)],exit_code=0,force_cpu='1') in route('cpu-planner-execution')
        outcome={k:pin(path.with_suffix('.'+k)) for k in ['stdout','stderr']}
    else:
        assert key in spec['run']
        path,outcome=shared(key,args(t),'1' if t['profile']=='flat' else '0')
    raw=get(path)
    physical(raw,t)
    gl=raw['physical_setup']['gl'] if t['family']=='g05' else raw['gl']
    logs(outcome,dict(gl=gl))
    gl_match(gl,link(q['prior_native_artifacts'][1])['gl'])
    if t['family']=='g05':
        assert gl['force_cpu']==(t['profile']=='flat') and gl['backend']==('gpu_greedy' if t['profile']=='full' else 'cpu_greedy')
    joined[key]=pin(path)
path,outcome=shared('recovery',['--column-coordinator-coverage-recovery-controls'],'1')
raw=get(path)
recovery(raw)
logs(outcome,raw)
for q in coordinator['coordinator_rows']:
    i=q['selected']
    if i==36:continue
    name=f'coord-{i+1:02d}'
    raw=route(name)
    assert raw['selected_case']==i and raw['selected_prefix']==-1 and raw['status'].startswith('PASS')
    if i>=38:coverage(raw,i)
    else:
        assert i==37 and raw['source_before_node'] and raw['foreign_requests']==0
        consumer=raw['consumer']
        assert all(consumer[k] for k in ['complete','data_preserved','current','inputs_current'])
        assert consumer['publication']>raw['before']['publication']
    logs({k:pin(prev/(name+'.'+k)) for k in ['stdout','stderr']},raw)
    gl_match(raw['gl'],link(q['prior_artifacts'][1])['gl'])
    joined[q['id']]=pin(prev/(name+'.json'))
assert len(joined)==69 and len(verdicts)==3 and set(joined)|set(verdicts)==set(cases)
assert source_snapshot(r)==s
save(b/'verification.json',dict(references=list(refs.values()),source_sha256=s['sha256'],layout=layout,cutoffs=totals,desktop=verdicts,shared=joined,wrapper_files=sorted(wrappers),kinds=len(v['kinds']),apis=len(v['apis'])))
print('K05',len(refs),len(joined),len(verdicts),totals)
