from pathlib import Path
import json,sys,hashlib,subprocess
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/j26-backing-r2'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_J26_BACKING_R2_2026_12_12.json'


if not __debug__:
    raise RuntimeError('Enable validation assertions')
sys.path.insert(0,str(r/'tools'))
from engine_build_provenance import source_snapshot
spec=read(contract)
for earlier in spec.get('failure',[]):
    assert ref(Path(earlier['path']))==earlier
reg=read(b/'registration.json')
assert reg['contract']==ref(contract) and reg['source']==source_snapshot(r)
previous=Path(spec['prior']['path'])
assert ref(previous)==spec['prior'] and read(previous)['head']==spec['head']
assert read(previous)['status']=='PASS_COMMITTED_J25_COMPOSE'
proof=previous.parent/'verification.json'
assert ref(proof)==read(previous)['verification']
artifacts=[ref(b/'registration.json')]
for name,cmd in zip(spec['steps'],spec['commands']):
    args=cmd.split()
    if name in ('policy','seam','world'):
        args[0]=str(b/args[0])
        artifacts.append(ref(Path(args[0])))
    elif name!='build':
        args[0]=str(b/args[0])
        args[-1]=str(b/(name+'.json'))
        artifacts.extend([ref(Path(args[0])),ref(Path(args[-1]))])
    outcome=b/(name+'.outcome.json')
    result=read(outcome)
    assert result['command']==args and result['exit_code']==0
    assert 0<result['seconds']<=(1800 if name=='build' else 300)
    artifacts.extend([ref(outcome),ref(b/(name+'.log'))])

def baseline(name):
    old=previous.parent/name
    assert ref(old) in read(proof)['artifacts']
    return read(old)

assert read(b/'storage.json')==baseline('storage.json')
assert read(b/'owner.json')==baseline('owner.json')

assert 'edit_mesh_remesh_policy_test: ok' in (b/'policy.log').read_text()
assert 'DigSeamQueueTest OK' in (b/'seam.log').read_text()
q=read(b/'edit.json')
assert q['status']=='PASS_DIRTY_EDIT_AND_SEAM' and read(b/'edit.outcome.json')['force']==1
from itertools import product
def neighbors(key):
    return {tuple(c+d for c,d in zip(key,delta)) for delta in product(range(-1,2),repeat=3)
            if sum(map(abs,delta))<=1}
low=-2**27
expected={
    'center':(1,{(0,-3,0)}),
    'corner':(8,{(-1,-2,0),(-2,-2,0),(-1,-3,0),(-1,-2,1)}),
    'face':(4,{(0,-3,0),(1,-3,0)}),
    'ring':(54,set(product(range(-2,2),range(-4,-1),range(-1,2)))),
    'edge':(7,{k for k in neighbors((low,0,0)) if k[0]>=low}),
    'burst':(14,neighbors((0,-3,0))|neighbors((1,-3,0)))}
assert [x['name'] for x in q['cases']]==list(expected)
def check(x,direct,hot):
    assert x['direct']==direct and x['hot']==hot and x['unit']==153
    assert x['coordinates']==sum(x['pre'])+direct+hot*x['unit']
    assert x['requests']<=x['coordinates'] and 0<x['actual']<=x['bound']
for x in q['cases']:
    direct,keys=expected[x['name']]
    assert set(map(tuple,x['keys']))==keys and len(x['keys'])==len(keys)
    burst=x['name']=='burst'
    check(x,direct,int(burst))
    if burst:
        assert x['selected']>=2 and x['seams']>0
        check(x['drain'],1,1)
    else:
        assert x['requests']==len(keys) and x['selected']==0
results=[]
for name,selected,prefix in [('gpu',36,-1),('cpu',37,-1),('gpu7',36,7),('cpu0',37,0)]:
    gpu=selected==36
    q=read(b/(name+'.json'))
    assert q['status'].startswith('PASS') and q['selected_case']==selected and q['selected_prefix']==prefix
    assert q['physical_seconds']<=10 and q['source_before_node'] and not q['foreign_requests']
    gl=q['gl']
    assert read(b/(name+'.outcome.json'))['force']==int(not gpu)
    assert gl['probed'] and gl['renderer'] and gl['version'] and gl['query_error']==0 and gl['force_cpu']==(not gpu)
    if gpu:
        assert (gl['major'],gl['minor'])>=(4,3) and gl['compute'] and gl['ssbo']
        assert min(gl['max_compute_invocations'],gl['max_ssbo_bindings'])>0
    consumer=q['consumer']
    assert consumer['complete'] and consumer['current'] and consumer['inputs_current']
    assert consumer['drawable'] and consumer['data_preserved'] and consumer['accepted_record_preserved']
    assert not any(consumer[x] for x in ('dirty','pending_gpu','cpu_owner'))
    assert consumer['gpu_live_draw']==gpu and bool(consumer['gpu_token'])==gpu
    if prefix>=0:
        assert q['accepted_before_retry'] and q['ordinary_refusals']>0 and q['allocation_point_captured']
        assert q['progress_preserved'] and 0<q['recovery_rounds']<=8
    else:
        assert q['gpu_source']['retired']==0 and q['gpu_source']['reads']==0
        if gpu: assert q['operation_kicks']>0 and consumer['ticks']>0
    rows=q['dirty_delivery']
    assert len(rows)==1+consumer['ticks']+2*(prefix<0)
    if prefix<0:
        assert q['deferred_refusals']>0 and q['deferred_retired']
        assert [x['requests'] for x in rows[-2:]]==[0,1]
        assert rows[-1]['actual']>rows[-2]['actual']
    low,high,sea=q['dirty_profile']
    assert low<=high
    band=max(1,min(high,sea+32)//16-max(low,sea-16)//16+1)
    cap,minimum,floor=q['dirty_credit']
    assert minimum>0
    for i,x in enumerate(rows):
        probe=prefix<0 and i>=len(rows)-2
        packed=gpu and not probe
        request=i-(len(rows)-2) if probe else (4 if i else 1)
        assert x['packets']==(cap//minimum if packed else 0)
        assert x['retries']==(0 if packed else 2048) and x['deferred']==(0 if packed else request)
        assert x['per_delivery']==1+2*(50+8+2+4*band)
        if packed:
            base=3*min(4,request)+2*x['packets']
            assert x['deliveries']-base in (request,max(request,floor))
        else:
            assert x['deliveries']==2*min(4,request)+2*(request>0)+request
        assert x['additional']==x['retries']+x['deferred']+x['deliveries']*x['per_delivery']
        assert x['coordinates']==sum(x['pre'])+x['additional']<=2**31-1
        assert x['requests']<=x['additional'] and 0<x['actual']<=x['bound']
    results.append(dict(name=name,passes=len(rows),renderer=gl['renderer'],requests=sum(x['requests'] for x in rows),
                        first=rows[0],retry=rows[-1] if prefix<0 else None,refusals=q.get('ordinary_refusals',0)))
assert 'world_mesh_service_test: OK' in (b/'world.log').read_text()
motion=[]
for name,selected in [('movegpu',36),('movecpu',37)]:
    route=read(b/(name+'.json'))
    assert route['status']=='PASS_DIRTY_MOTION' and route['selected']==selected
    gl=route['gl']
    assert gl['probed'] and gl['renderer'] and gl['query_error']==0 and gl['force_cpu']==(selected==37)
    if selected==36:
        assert gl['compute'] and gl['ssbo'] and min(gl['max_compute_invocations'],gl['max_ssbo_bindings'])>0
    before,refused,retry=route['passes']
    for i,x in enumerate(route['passes']):
        assert len(x['sources'])==8 and sum(x['sources'])>=1
        assert x['coordinates']==sum(x['sources'])+sum(x['pre'])
        assert x['checks']==2+x['staged'] and bool(x['staged'])==(i==2)
        assert bool(x['refusals'])==(i==1)
        assert x['held']==(i!=2) and x['dirty']==(i==2)
        assert 0<x['actual']<=x['retained']<=x['transient']
        assert x['both']==x['original']+x['transient']
        if selected==36:assert x['sources'][6]==1
        else:assert x['sources'][0]>=1
    assert before['actual']==refused['original']==refused['actual']==retry['original']
    assert retry['sources']==refused['sources']
    motion.append(route)
deferred=read(b/'deferred.json')
assert deferred['status']=='PASS_DIRTY_DEFERRED'
admit,restore=deferred['prefixes']
assert admit>=2 and restore>=3
done=0
for i,(before,requested,count,queued,limit,actual,retained) in enumerate(deferred['drains']):
    assert before==256-done>0 and requested=={0:0,2:3}.get(i,256)
    assert count==min(requested,max(1,before//4))
    assert limit==max(2,done+1)+2+count and 0<actual<=retained
    done+=count
    assert queued==max(2,done+1)<=limit
assert done==256 and queued==257
reconcile=[]
for name,selected in [('recgpu',36),('reccpu',37)]:
    route=read(b/(name+'.json'))
    assert route['status']=='PASS_DIRTY_RECONCILE' and route['selected']==selected
    gl=route['gl']
    assert gl['probed'] and gl['renderer'] and gl['query_error']==0 and gl['force_cpu']==(selected==37)
    if selected==36:
        assert gl['compute'] and gl['ssbo'] and min(gl['max_compute_invocations'],gl['max_ssbo_bindings'])>0
    rows=route['passes']
    for row in rows:
        assert sum(row['pre'])+row['before']==row['count']
        assert 0<row['actual']<=row['upper']
        assert 0<=row['left']<=row['before']
    i=0
    assert len(route['prefixes'])==3
    for kind,attempts in enumerate(route['prefixes']):
        assert attempts>=3
        for fail in [0]+[1,0]*attempts:
            x=rows[i]
            assert x['raa']==(kind==2) and x['before']==1 and x['left']==x['refused']==fail
            assert x['calls']==[int(kind==1),int(kind!=1),0,0,0]
            i+=1
    absent,merged,many,tail,active,follow=rows[i:]
    for row,raa,source,left,first in [(absent,False,2,0,1),(merged,True,1,0,0),
                                      (many,True,13,1,12),(tail,True,1,0,1)]:
        assert (row['raa'],row['before'],row['left'],row['calls'])==(raa,source,left,[0,first,0,0,0])
    assert not active['raa'] and follow['raa'] and follow['before']>=1
    for row in (active,follow):
        assert row['before']==row['left'] and not any(row['calls'])
    reconcile.append(dict(name=name,prefixes=route['prefixes'],passes=len(rows),held=[active,follow],renderer=gl['renderer']))
repairs=read(b/'repairs.json')
assert repairs['status']=='PASS_DIRTY_REPAIRS'
rows=repairs['passes']
assert len(rows)==15
assert [x['source'] for x in rows]==[0]*4+[1]*4+[2]*7
assert [x['request'] for x in rows]==[0,0,2**31-1,1,0,1,1,2**31-1,0]+[1]*6
assert [x['frame'] for x in rows[8:]]==[1,1,1,2,3,4,5]
assert [x['queued'] for x in rows]==[0,4,8,8,0,0,1,2,0,0,0,0,0,1,2]
assert [x['before'] for x in rows]==[8,8,4,1,3,3,3,2,2,2]+[3]*5
assert [x['after'] for x in rows]==[8,4,0,0,3,3,2,0,2]+[3]*6
for i,x in enumerate(rows):
    assert x['refused']==int(i in (0,5,10))
    n=x['before']
    if x['source']==1:
        n=min(n,max(0,min(4,x['request'])))
    if x['source']==2:
        n=n+x['published'] if x['request']>0 else 0
    assert x['count']==sum(x['pre'])+n
    assert 0<x['actual']<=x['upper']
    calls=x['calls']
    assert sum(calls[:2])=={1:4,2:4,5:1,6:1,7:1,13:1,14:1}.get(i,0)
    assert calls[2:]==[int(i>=13),0,0]
rebuild=[]
for name,selected in [('buildgpu',36),('buildcpu',37)]:
    route=read(b/(name+'.json'))
    assert route['status']=='PASS_DIRTY_REBUILD' and route['selected']==selected
    gl=route['gl']
    assert gl['probed'] and gl['renderer'] and gl['query_error']==0 and gl['force_cpu']==(selected==37)
    if selected==36:
        assert gl['compute'] and gl['ssbo'] and min(gl['max_compute_invocations'],gl['max_ssbo_bindings'])>0
    assert route['retry']==[3,2] and route['held']==[10,8,12,[0,10,0,0,0]]
    assert len(route['passes'])==4
    for i,x in enumerate(route['passes']):
        assert (x['n'],x['force'],x['visible'],x['skip'])==(i,i==2,int(i==1),i==0)
        assert len(x['queues'])==13 and x['workers']==2112 and x['deferred']==i
        assert x['direct']==sum(x['queues'])+x['resident']+i+x['workers']
        assert x['additional']==x['direct']+x['deliveries']*x['cost']
        assert x['coordinates']==sum(x['pre'])+x['additional']<=2**31-1
        assert 0<x['actual']<=x['upper'] and x['scan']<=x['scan_limit']
        assert len(x['visits'])==len(x['caps'])==15
        assert all(0<=a<=b for a,b in zip(x['visits'],x['caps']))
        assert x['visits'][13]==i
    assert route['passes'][2]['visits'][11]>0
    loaded=route['passes'][3]
    assert sum(loaded['pre'][:2])>96 and min(loaded['pre'][:2])>0
    assert loaded['visits'][1]>96 and sum(loaded['visits'][2:10])>0
    assert loaded['resident']>=110
    rebuild.append(route)
assert read(b.parent/'j25-traversal-r1/traversal.outcome.json')['exit_code']==1
assert len(spec['steps'])==len(spec['commands'])==31
traversal=read(b/'traversal.json')
assert traversal['status']=='PASS_DIRTY_TRAVERSAL' and traversal['positions']==16**3
rows=traversal['admissions']
assert len(rows)==6
assert [x['marked'] for x in rows]==[0,0,0,1,1,1]
assert [x['height'] for x in rows]==[1,1,0,3,1,1]
assert [x['resident'] for x in rows]==[0,1,1,1,1,1]
for x in rows:
    assert x['count']==sum(x['pre'])+min(x['resident'],x['height'])
    assert x['calls']==[0,x['marked'],0,0,0] and 0<x['actual']<=x['upper']
ticks=[]
for name,selected in [('tickgpu',36),('tickcpu',37)]:
    route=read(b/(name+'.json'))
    assert route['status']=='PASS_DIRTY_TICK' and route['selected']==selected
    gl=route['gl']
    assert gl['probed'] and gl['renderer'] and gl['query_error']==0 and gl['force_cpu']==(selected==37)
    if selected==36:
        assert gl['compute'] and gl['ssbo'] and min(gl['max_compute_invocations'],gl['max_ssbo_bindings'])>0
    a,c,n,m,accepted=route['replacement']
    assert a!=c and n==m>0 and accepted is False
    assert len(route['ticks'])==2
    for pressure,tick in enumerate(route['ticks']):
        assert tick['valid'] and tick['finished'] and tick['pressure']==pressure
        rows=tick['rows']
        assert 1<len(rows)<=32 and tick['peak']==max(x['transient'] for x in rows)
        stages=[x['stage'] for x in rows]
        assert stages[0]==stages[-1]==0 and all((s==0)==(i%2==0) for i,s in enumerate(stages))
        assert [s for s in stages if s in (1,3,4,6)]==[1,3,4,6]
        for j,x in enumerate(rows):
            assert 0<x['before']<=x['retained']<=x['transient'] and 0<x['after']<=x['retained']
            assert x['coordinates']==x['prior']+x['additional']<=2**31-1
            if j:assert rows[j-1]['after']==x['before']
            assert x['resident']==rows[0]['resident']>0
            if x['stage']==0: assert x['additional'] in (x['resident'],x['resident']+1)
            if x['stage']==1: assert x['additional']==0 and x['request']==(320 if pressure else 1200)
            if x['stage']==2: assert x['transient']>=x['before']+x['retained']
    ticks.append(route)
    second,intervals,peak=route['rebound']
    assert second==route['replacement'][1] and intervals>=9 and peak>0
settings=[]
for name,selected in [('setgpu',36),('setcpu',37)]:
    route=read(b/(name+'.json'))
    assert route['status']=='PASS_DIRTY_SETTINGS' and route['selected']==selected
    gl=route['gl']
    assert gl['probed'] and gl['renderer'] and gl['query_error']==0 and gl['force_cpu']==(selected==37)
    if selected==36:
        assert gl['compute'] and gl['ssbo'] and min(gl['max_compute_invocations'],gl['max_ssbo_bindings'])>0
    assert len(route['passes'])==(3 if selected==36 else 2)
    refused,retry=route['passes'][:2]
    assert refused['sources']==retry['sources'] and refused['before']==refused['actual']==retry['before']
    assert retry['sources'][6 if selected==36 else 0]>0 and retry['staged']>0
    for i,x in enumerate(route['passes']):
        assert len(x['sources'])==13 and x['policy']==(i==2)
        assert bool(x['sources'][11])==x['policy']
        assert x['checks']==2+x['staged'] and bool(x['refusals'])==(i==0)
        assert x['held']==(i==0) and x['dirty']==(i!=0)
        assert x['coordinates']==sum(x['pre'])+sum(x['sources'])
        assert 0<x['actual']<=x['retained']<=x['transient']
        assert x['both']==x['before']+x['transient']
    paths,calls,count,bound,actual=route['paths']
    assert paths>=2 and sum(calls)>0 and count>=paths and 0<actual<=bound
    settings.append(route)
history=[]
for name,selected in [('historygpu',36),('historycpu',37)]:
    route=read(b/(name+'.json'))
    assert route['status']=='PASS_DIRTY_HISTORY' and route['selected']==selected
    gl=route['gl']
    assert gl['probed'] and gl['renderer'] and gl['query_error']==0 and gl['force_cpu']==(selected==37)
    if selected==36:
        assert gl['compute'] and gl['ssbo'] and gl['max_compute_invocations']>0
    residents,start,seam,extra,reserve=route['inputs']
    assert 3<=start[0]<=residents and 3<=seam[0]<=27
    assert extra==residents+27+513+1 and reserve==256
    n,retained,transient,simultaneous=route['limits']
    assert n==sum(route['pre'])+extra and len(route['pre'])==4
    cells=route['cells']
    assert len(cells)==12 and route['checks']==1032
    assert transient==retained+max(row[5] for row in cells)
    assert simultaneous==retained+transient
    full,both,empty,last=route['bytes']
    assert 0<empty<full<=retained and full<both<=simultaneous and 0<last<=retained
    for a,c,e,count,cap,buffer in cells:
        assert max(a,c,e)<=cap and count<=n and buffer>0
    assert cells[1][3]==cells[2][3]==cells[5][3]==513 and cells[0][3]==0
    assert cells[2][1]>=513 and cells[5][1]>=257
    history.append(route)
resident=[]
for name,selected in [('residentgpu',36),('residentcpu',37)]:
    route=read(b/(name+'.json'))
    assert route['status']=='PASS_DIRTY_RESIDENT' and route['selected']==selected
    gl=route['gl']
    assert gl['probed'] and gl['renderer'] and gl['query_error']==0 and gl['force_cpu']==(selected==37)
    if selected==36:
        assert gl['compute'] and gl['ssbo'] and gl['max_compute_invocations']>0
    n,a,b0,pin,ray,cap,retained,transient=route['profile']
    assert n>=3 and cap==a+b0+pin+ray+2*n and 0<retained<transient
    assert len(route['rows'])==32
    prior=-1
    for j,(x,rev,count,calls,coords,limit,actual,queued,tickets) in enumerate(route['rows']):
        assert x==-5-j and rev>prior and count==n and tickets==1
        assert len(calls)==5 and calls[0]>0 and calls[1]>0 and sum(calls)>n
        assert 0<queued<=coords<=cap and coords>=n and 0<actual<=limit<=retained
        prior=rev
    resident.append(route)
retire=[]
for name,selected in [('retiregpu',36),('retirecpu',37)]:
    route=read(b/(name+'.json'))
    old=read(b.parent/'j25-retire-r1'/(name+'.json'))
    assert old['status']=='FAIL' and old['selected']==route['selected']==selected
    assert route['status']=='PASS_DIRTY_RETIRE'
    gl=route['gl']
    assert gl['probed'] and gl['renderer'] and gl['query_error']==0 and gl['force_cpu']==(selected==37)
    if selected==36:
        assert gl['compute'] and gl['ssbo'] and gl['max_compute_invocations']>0
    assert len(route['rows'])==len(old['rows'])==len(route['intake'])==3
    for mode,(a,c,q) in enumerate(zip(old['rows'],route['rows'],route['intake'])):
        assert a['mode']==c['mode']==mode and a['key']==c['key'] and c['key'][1]<0
        assert a['gpu']==c['gpu']==(selected==36) and a['raa'] and a['repin']
        assert a['pending']==(selected==36 and mode==1)
        if mode==0: assert a['reinserted']
        assert not any(c[k] for k in ('raa','pending','held','pin','repin','reinserted'))
        assert c['neighbors'] and c['changed']==(mode==2) and c['fresh'] and c['after']!=c['before']
        owners=q['owners']
        assert len(owners)==8 and owners[0]>=3 and (owners[5]>0)==(selected==36)
        assert q['calls']==[0,0,3,0,3] and q['region']==9 and q['reserve']==257
        assert q['coordinates']==sum(q['pre'])+sum(owners)+q['resident']+q['region']
        assert 0<q['actual']<=q['retained']
    retire.append(route)
proofs=spec['proofs']
assert set(proofs)==set('interval reserve ingress cooperative relight delivery edits motion deferred reconcile repairs rebuild traversal tick settings history resident retire'.split())
ledger=read(d/'ENGINE_REMEDIATION_REMAINING_PLAN_2026_12_03.json')['steps'][4]['live_domain_execution_contract']
for label,item in proofs.items():
    path=Path(item['path'])
    assert ref(path)==item
    prior=read(path)
    assert prior['clean'] and prior['status']=='PASS_COMMITTED_J25_'+label.upper()
    assert ledger['J25_'+label+'_witness']['status']==prior['status']
    assert ledger['J25_'+label+'_receipt']==prior['receipt']
    subprocess.run(['git','merge-base','--is-ancestor',prior['head'],spec['head']],check=True,timeout=10)
    for k in ('receipt','verification'):
        assert ref(Path(prior[k]['path']))==prior[k]
    receipt=read(Path(prior['receipt']['path']))
    assert receipt['status'].startswith('PASS_J25_')
    assert receipt['verification']==prior['verification']
    assert read(Path(prior['verification']['path']))['status']==receipt['status']

def project(origin,n,reserve):
    assert len(origin)==12
    buffers=[]
    nodes=0
    for i,(elements,old) in enumerate(origin):
        requested=reserve if i in (0,1,2,3,5,7,8,9) else 0
        if i<3:
            raw=12*max(old,requested,n if i==2 else 3*n//2)
        else:
            minimum=max(8,n,requested)
            bucket=1<<(minimum-1).bit_length()
            growth=max([8]+[8*x for x in (8,16,32,64,128,256) if x<n])
            raw=16*max(old,bucket,growth)
            nodes+=(max(elements,n)+1)*(40 if i==11 else 32)
        buffers.append(raw+39*(raw>=4096))
    retained=sum(buffers)+nodes
    return [n,reserve,retained,retained+max(buffers),2*retained+max(buffers)]

prefixes=[]
for route in ticks:
    assert route['mixed']==[3]+project([[0,0]]*3+[[0,8]]*9,2,4096)
    for tick in route['ticks']:
        high=reserve=0
        for row in tick['rows']:
            high=max(high,row['prior']+row['additional'])
            reserve=max(reserve,row['request'])
            expected=project(tick['origin'],high,reserve)
            assert expected==row['chain'],(expected,row['chain'])
            assert row['retained']<=expected[2] and row['transient']<=expected[4 if row['stage']==2 else 3]
        prefixes.append(dict(selected=route['selected'],pressure=tick['pressure'],steps=len(tick['rows']),bound=expected))
backing=read(b/'backing.json')
assert backing['status']=='PASS_DEFERRED_BACKING'
assert backing['layout']==[40,40]
def table(n,buckets):
    return 32*(n+1)+16*buckets+39*(buckets>=256)
def amount(slots,n,a,m,z):
    return slots*12+table(n,a)+table(m,z)
rows=backing['sources']
assert len(rows)==4
for row,expected in zip(rows,[(0,0,8,0,8),(256,256,512,513,1024),(256,0,512,0,1024),(256,1,512,1,1024)]):
    assert tuple(row[:-1])==expected and row[-1]==amount(*expected)
slots,n,a,m,z,live,transient,peak,count,dirty,total,checks=backing['projection']
assert [slots,n,a,m,z,live]==rows[1]
assert transient==live+512*16+39 and live<=peak<=transient
assert count==64+513 and total==transient+dirty and checks==517
assert dirty==project([[0,0]]*3+[[0,8]]*9,count,0)[3]
transfer,queued,ring,raa,actual,remaining,combined=backing['transfer']
assert (transfer,queued,ring,raa)==(77,141,192,0)
assert remaining==amount(256,192,512,0,64)
assert actual>0 and actual+remaining<=combined
status='PASS_J26_BACKING_AND_TRANSFER'
v=dict(status=status,source=reg['source']['sha256'],contract=ref(contract),
       backing=backing,prefixes=prefixes,proofs=proofs,retire=retire,resident=resident,history=history,settings=settings,ticks=ticks,traversal=traversal,rebuild=rebuild,repairs=repairs,reconcile=reconcile,deferred=deferred,motion=motion,results=results,J25_complete=True,J26_complete=True,artifacts=artifacts)
out=b/'verification.json'
if out.exists():
    assert read(out)==v
else:
    save(out,v)
print(status)
