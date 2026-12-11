"""Independent join of real boundary source omission, restoration and context proof."""
import copy,hashlib,json,re,runpy,subprocess,sys
from pathlib import Path
R=Path(__file__).resolve().parents[3];sys.path.insert(0,str(R/'tools'))
from engine_build_provenance import source_snapshot,validate_record
B=R/'build/desktop-msvc/s4-blockmerge-source/n14-m05-c06-source-controls-r1';REFS={}
def ref(p):
    p=Path(p);b=p.read_bytes();v=dict(path=str(p.resolve()),sha256=hashlib.sha256(b).hexdigest(),bytes=len(b));REFS[v['path']]=v;return v
def read(p):ref(p);return json.loads(Path(p).read_text(encoding='utf-8-sig'))
def verify(v):assert ref(v['path'])==v,v['path'];return Path(v['path'])
def linked(v):return read(verify(v))
def process(v,code=0,limit=1200):
    assert v['exit_code']==code and not v['timeout'] and 0<v['seconds']<=limit
    verify(v['stdout']);verify(v['stderr'])
def operation(v,selected,positive):
    assert v['selected_case']==selected and v['selected_prefix']==-1 and v['implemented'] and 'exception' not in v
    assert v['passed'] is positive and v['semantic_source_before_node'] is positive and v['same_input_retry_complete'] is positive
    assert v['status'].startswith('PASS') if positive else v['status']=='FAIL'
    assert all(v[k] for k in ('common_source_before_node','data_preserved','hot_source_preserved','mask_union_preserved'))
    assert v['expected_cold_nodes']==v['observed_node_requests']==1
    assert v['request_sizes']==v['attempt_request_sizes'] and len(v['request_sizes'])==v['baseline_requests'] and v['request_sizes'][0]==304
    c=v['consumer'];assert c['queue']==c['set']==1 and c['queue_owns_input'] and c['record_present'] and c['no_fake_unknown_peer_generation']
    assert c['record_face_mask']==(1 if selected==13 else 63)
    assert c['demand_present'] is (selected in (10,11))
    assert c['demand_face_mask']==(63 if selected in (10,11) else 0) and c['desired_coverage']==0
    assert not v['whole_N_qualified'] and not v['physical_publication_consumer_qualified']
def contexts(v):
    assert v['status']=='PASS_SCOPED_B05_COORDINATOR_CONTEXTS_REQUIRES_C06_JOIN_AND_C08' and 'exception' not in v
    assert [x['id'] for x in v['cases']]==['K01','K02','K03','K04','K05','K06'] and all(x['passed'] for x in v['cases'])
    k={x['id']:x['detail'] for x in v['cases']}
    assert k['K01']==dict(actual_callback=True,passive_requests=0,queries_per_state=8)
    assert len(set(k['K02']['rejected']))==23 and k['K02']['accepted_source_unchanged']
    assert {'overflow','missing_producer','foreign_actual_owner','frame','epoch','revision','clock'}<=set(k['K02']['rejected'])
    assert k['K03']['actual_frame_input_invalidation'] and k['K04']['foreign_requests']==k['K04']['missing_requests']==0
    assert k['K05']['queries_per_state']==8 and len(k['K05']['factory_states'])==12
    for i,x in enumerate(k['K05']['factory_states']):assert x==dict(mode=i,rejected=True,query_requests=0)
    assert k['K06']['actual_destruction_and_replacement'] and k['K06']['expired_query_requests']==0
def physical(v):
    assert 'exception' not in v and v['passed'] and v['semantic_source_before_node'] and v['data_preserved'] and v['peer_edits_preserved']
    assert v['selected_case']==10 and v['selected_prefix']==-1
    g=v['actual_gl'];assert g['major']>=3 and g['renderer'] and g['query_error']==0
    p=v['publication_after'];assert all(p[k] for k in ('current_publication','drawable','current_inputs','settled','live_binding'))
    t=p['target_demand'];assert t['face_mask']==0 and t['published_coverage']>=t['desired_coverage']
    stages=v['drain_stages'];assert 0<len(stages)<=32 and stages[-1]['current_drawable'] and all(x['data_preserved'] for x in stages)
    assert v['actual_current_drawable']
def main():
    assert not (B/'verification.json').exists(),'fresh independent proof only'
    s=read(B/'summary.json');reg=linked(s['registration']);contract=linked(reg['contract']);verify(reg['driver'])
    assert reg['head']==contract['baseline'] and source_snapshot(R)==reg['source']
    original=verify(reg['original']).read_bytes();omitted=verify(reg['omitted']).read_bytes();marker=b'  const auto &store=world.GetColumnRecords();'
    assert original.count(marker)==1 and omitted==original.replace(marker,b'  if(kind==ColumnRecordProducerKind::CoordinatorFaceDebt||kind==ColumnRecordProducerKind::CoordinatorFaceMask)return {};\n'+marker,1)
    current=R/'src/World/Streaming/ChunkEmergeCoordinator.cpp';assert current.read_bytes()==original;ref(current)
    restored=read(B/'source-restoration.json');assert restored['exact_bytes'] and restored['snapshot']==reg['source'];verify(restored['source'])
    omitted_source=read(B/'omitted-source.json');difference=[k for k in reg['source']['files'] if reg['source']['files'][k]!=omitted_source['files'][k]]
    assert difference==['src/World/Streaming/ChunkEmergeCoordinator.cpp']
    build=['cmake','--build','build/desktop-msvc','--config','Release','--target','world_owned_storage_test','--parallel','8']
    for label in ('omission-build','restoration-build'):
        v=read(B/label/'outcome.json');process(v);assert v['command']==build
    assert len(s['rows'])==12;rows={}
    for row in s['rows']:
        positive=row['phase']!='omission';v=linked(row['outcome']);process(v,0 if positive else 1);verify(row['executable']);raw=linked(row['raw'])
        assert v['command']==[row['executable']['path'],'--column-coordinator-record-writers-case',str(row['case']),'-1',row['raw']['path']]
        assert row['source']==(reg['source'] if positive else omitted_source)['sha256'];operation(raw,row['case'],positive);rows[row['phase'],row['case']]=raw
    assert len(rows)==12
    for selected in contract['cases']:
        before,negative,after=[copy.deepcopy(rows[phase,selected]) for phase in ('baseline','omission','restored')]
        assert before==after
        for value in (before,negative):
            for key in ('status','passed','semantic_source_before_node','same_input_retry_complete'):value.pop(key)
        assert before==negative,'real data/repair/requests must survive missing attribution'
    checks={}
    for row in s['checks']:
        out=linked(row['outcome']);process(out);assert out['command'][0]==s['rows'][-1]['executable']['path'];checks[row['id']]=linked(row['raw'])
    assert set(checks)=={'contexts','lifecycle','birth','pricing','physical'};contexts(checks['contexts'])
    failed_physical=checks['physical'];assert not failed_physical['actual_current_drawable'] and not failed_physical['publication_after']['current_publication']
    assert len(failed_physical['drain_stages'])==32 and failed_physical['data_preserved'] and failed_physical['peer_edits_preserved']
    assert any(c['unknown_count']==25 for p in failed_physical['publication_after']['peer_demands'] for c in p['light_input_contexts'])
    supplement=B.with_name('n14-m05-c06-physical-route-r1');supreg=read(supplement/'registration.json');linked(supreg['amendment']);verify(supreg['driver']);verify(supreg['prior']);verify(supreg['executable'])
    assert supreg['source']==reg['source'] and supreg['executable']['sha256']==s['rows'][-1]['executable']['sha256']
    supout=read(supplement/'outcome.json');process(supout)
    assert supout['command']==[supreg['executable']['path'],'--column-coordinator-consumer-edit-halo','10','-1',str(supplement/'raw.json')]
    assert supout['environment']=={'CUBATARIUM_FORCE_CPU':'0'}
    checks['physical']=read(supplement/'raw.json');physical(checks['physical'])
    gl=re.findall(r'\[RenderBackendCaps\] probe version="([^"]+)" renderer="([^"]+)" compute=([01]) ssbo=([01]) mdi=([01])',verify(supout['stderr']).read_text())
    assert len(gl)==1 and gl[0][1]==checks['physical']['actual_gl']['renderer'] and gl[0][0].startswith(str(checks['physical']['actual_gl']['major'])+'.'+str(checks['physical']['actual_gl']['minor']))
    life=runpy.run_path(str(Path(__file__).with_name('m04_b06_verify.py')))['lifecycle'];life(checks['lifecycle'])
    pricing_module=Path(__file__).with_name('n14_m05_c03_owner_pricing_verify.py');ref(pricing_module)
    pricing=runpy.run_path(str(pricing_module))['pricing'];pricing(checks['pricing'])
    birth=checks['birth'];assert [x['id'] for x in birth['cases']]==['D1','D2','D3','D4','D5'] and all(x['passed'] for x in birth['cases']) and 'exception' not in birth
    layout=checks['lifecycle']['layout'];assert [layout[k] for k in ('record','observed_node','observed_sentinel','fixed_source')]==[240,304,304,344]
    # The producer factory's common guards and store validator cover every admitted
    # coordinator kind; context route uses SoftHeld, omission executes Debt/Mask.
    text=current.read_text(encoding='utf-8');start=text.index('ColumnRecordBirthProducer UChunkEmergeCoordinator::MakeRecordBirthProducer(');end=text.index('\n}',start)+2;factory=text[start:end]
    assert 'kind<ColumnRecordProducerKind::CoordinatorSoftHeld' in factory and 'kind>ColumnRecordProducerKind::CoordinatorNeighborDebt' in factory
    assert 'data.kind=kind;' in factory and 'kind==' not in factory
    for name in ('src/Test/ColumnCoordinatorSourceContextFixture.h','src/Test/ColumnCoordinatorActualWriterFixture.h','src/Test/ColumnRecordSourceLifecycleFixture.h','src/World/Streaming/ColumnRecord.h','src/World/Streaming/ColumnRecordBirthSource.h','src/Test/BoundaryRepairOwnerPricingFixture.h'):
        ref(R/name);assert reg['source']['files'][name]==hashlib.sha256((R/name).read_bytes()).hexdigest()
    canonical=read(B/'canonical-summary.json');out=linked(canonical['outcome']);process(out,limit=2400)
    validate_record(linked(canonical['provenance']),reg['source'],verify(canonical['executable']));validate_record(read(B/'release-provenance.json'),reg['source'],R/'bin/Cubatarium.exe')
    controls=[]
    def reject(label,value,mutate,checker):
        bad=copy.deepcopy(value);mutate(bad)
        try:checker(bad)
        except (AssertionError,KeyError):controls.append(label)
        else:raise AssertionError('reader accepted altered '+label)
    positive=rows['restored',10]
    for key in ('semantic_source_before_node','data_preserved','common_source_before_node'):
        reject(key,positive,lambda v,k=key:v.__setitem__(k,False),lambda v:operation(v,10,True))
    for key,value in [('queue_owns_input',False),('record_face_mask',0)]:
        reject(key,positive,lambda v,k=key,x=value:v['consumer'].__setitem__(k,x),lambda v:operation(v,10,True))
    reject('unexpected omission PASS',rows['omission',10],lambda v:v.__setitem__('semantic_source_before_node',True),lambda v:operation(v,10,False))
    reject('passive allocation',checks['contexts'],lambda v:v['cases'][0]['detail'].__setitem__('passive_requests',1),contexts)
    reject('expired source',checks['contexts'],lambda v:v['cases'][-1]['detail'].__setitem__('actual_destruction_and_replacement',False),contexts)
    reject('strong owner',checks['lifecycle'],lambda v:next(x for x in v['cases'] if x['id']=='L07')['detail']['actual_query_states'][0].__setitem__('strong_count_preserved',False),life)
    reject('fixed price',checks['pricing'],lambda v:v.__setitem__('coordinator_inline_bytes',697),pricing)
    reject('current publication',checks['physical'],lambda v:v['publication_after'].__setitem__('current_publication',False),physical)
    reject('live binding',checks['physical'],lambda v:v['publication_after'].__setitem__('live_binding',False),physical)
    proof=dict(status='PASS_M05_C06_REAL_BOUNDARY_OMISSION_CONTEXT_RESTORATION_AND_PRICES',operation_cases=4,phases=3,context_cases=6,lifecycle_cases=9,physical_cases=1,original_physical_precondition_FAIL_preserved=True,actual_GL_probe=gl[0],negative_controls=controls,source=reg['source']['sha256'],record_payload_bytes=240,record_node_bytes=304,record_sentinel_bytes=304,fixed_record_source_bytes=344,coordinator_inline_bytes=696,coordinator_constructor_requested_bytes=984,coordinator_heap_and_constructor_requested_bytes=1680,source_restored_exactly=True,C06_complete=True,M05_complete=False,N14_complete=False,whole_N_qualified=False,full_S0_S6_complete=False,references=list(REFS.values()))
    (B/'verification.json').write_text(json.dumps(proof,indent=2)+'\n',encoding='utf-8');print(proof['status'],len(REFS),'references',len(controls),'reader controls')
if __name__=='__main__':main()
