"""Production six-source Terrain union;five-domain N join remains separate."""
import hashlib
import json
from pathlib import Path
import sys

ROOT=Path(__file__).resolve().parents[3]
sys.path.insert(0,str(ROOT/'tools'))
from engine_build_provenance import source_snapshot,validate_record
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def function(text,signature):
    start=text.index(signature);opening=text.index('{',start);depth=1;end=opening+1
    while depth:
        if text[end]=='{':depth+=1
        elif text[end]=='}':depth-=1
        end+=1
    return text[start:end]

def main():
    base=Path(sys.argv[1]).resolve();refs=[]
    def reference(p):
        data=p.read_bytes();refs.append({'path':str(p.resolve()),'bytes':len(data),'sha256':hashlib.sha256(data).hexdigest()})
    source=source_snapshot(ROOT);assert read(base/'registration.json')['source']==source
    execution=read(base/'execution.json');assert execution['source_frozen'] and execution['source_sha256']==source['sha256']
    contract_path=ROOT/'docs/streaming/S4_02_M06_K02_CREATOR_C08_TERRAIN_UNION_BINDING_CONTRACT_2026_12_12.json';contract=read(contract_path)
    old={};current={}
    for r in contract['preimages']:
        p=Path(r['path']);data=p.read_bytes();assert len(data)==r['bytes'] and hashlib.sha256(data).hexdigest()==r['sha256']
        name=p.as_posix().split('/preimages/',1)[1];old[name]=p.read_text(encoding='utf-8-sig');current[name]=(ROOT/name).read_text(encoding='utf-8-sig');reference(p);reference(ROOT/name)
    name='src/World/Streaming/WorldStreaming.cpp';text=current[name]
    for signature in ['TerrainAdmittedUnionSource UWorldStreaming::ReadTerrainAdmittedUnionSource(', 'bool UWorldStreaming::IsTerrainAdmittedUnionSourceCurrent(']:text=text.replace(function(text,signature)+'\n\n','')
    assert text==old[name],'all old streaming writers/admission/consumers/callbacks must remain exact'
    name='src/World/Core/WorldCooperativeOps.cpp';text=current[name]
    accessor=function(text,'GenerationColumnSourceBank::AdmittedSummary UWorldCooperativeSession::ReadTerrainWorkerAdmittedSource(')
    for signature in ['GenerationColumnSourceBank::AdmittedSummary UWorldCooperativeSession::ReadTerrainWorkerAdmittedSource(', 'bool UWorldCooperativeSession::IsTerrainWorkerAdmittedSourceCurrent(']:text=text.replace(function(text,signature)+'\n\n','')
    assert text==old[name],'all old cooperative producer/reset/queue/consumer paths must remain exact'
    assert 'GenerationPlanEnvironment(*world.BlockRegistry)' in accessor and 'WorkerSources->bank.ReadAdmitted(env)' in accessor and 'ParallelGen' not in accessor
    name='src/World/Streaming/WorldStreaming.h';text=current[name].replace('#include "World/Streaming/TerrainAdmittedUnionSource.h"\n','')
    text=text.replace('  TerrainAdmittedUnionSource ReadTerrainAdmittedUnionSource(const UWorld &world) const noexcept;\n','').replace('  bool IsTerrainAdmittedUnionSourceCurrent(const UWorld &world,const TerrainAdmittedUnionSource &source) const noexcept;\n','')
    assert text==old[name],'no owned streaming fields or layout changes'
    name='src/World/Core/WorldCooperativeOps.h';text=current[name].replace('  GenerationColumnSourceBank::AdmittedSummary ReadTerrainWorkerAdmittedSource(const UWorld &world) const noexcept;\n','').replace('  bool IsTerrainWorkerAdmittedSourceCurrent(const UWorld &world,const GenerationColumnSourceBank::AdmittedSummary &source) const noexcept;\n','')
    assert text==old[name],'no owned session fields or layout changes'
    for name in ['src/World/Streaming/CooperativeTerrainHandoffSource.h','src/World/Chunks/TerrainCreationSource.h','src/Test/TerrainUnionFixture.h']:assert current[name]==old[name]
    header=ROOT/'src/World/Streaming/TerrainAdmittedUnionSource.h';text=header.read_text(encoding='utf-8-sig')
    for token in ['retained.creation.manager!=handoff.manager','same(retained.creation.clock,handoff.clock)','grid.owner!=handoff.operation','grid.world!=handoff.world','grid.epoch!=handoff.input.epoch','grid.frame!=handoff.frame','grid.manager_revision!=retained.creation.input_revision','cooperative.owner!=&root->bank','cooperative.revision!=handoff.worker.outputs.revision','scheduler.revision!=handoff.generation.source.revision','scheduler.environment.Same(cooperative.environment)','n>=UINT64_MAX-sum']:
        assert token in text,token
    for forbidden in ['std::vector','std::string','std::shared_ptr','GetResidentTerrainColumnCount','declarations[']:
        assert forbidden not in text,forbidden
    read_body=function(current['src/World/Streaming/WorldStreaming.cpp'],'TerrainAdmittedUnionSource UWorldStreaming::ReadTerrainAdmittedUnionSource(')
    assert read_body.index('if(!out.handoff.ColumnsUpper()||!out.retained.ColumnsUpper())return out;')<read_body.index('GetAdmittedGenerationOutputSourceSnapshot')
    assert 'IsTerrainAdmittedUnionSourceCurrent(world,out)' in read_body
    union=read(base/'union.json');assert union['status']=='PASS_PRODUCTION_TERRAIN_UNION_CANDIDATE_CASES'
    candidate=read(base/'candidate.json');assert candidate['status']=='PASS_ACTUAL_TERRAIN_UNION_CANDIDATE_PRODUCTION_BINDING_OPEN'
    assert {c['id'] for c in union['cases']}=={c['id'] for c in candidate['cases']} and len(union['cases'])==6 and all(c['passed'] for c in union['cases'])
    sums=0
    def inspect(value):
        nonlocal sums
        if isinstance(value,dict):
            if 'parts_R_H_E_G_Qs_Qc' in value:assert sum(value['parts_R_H_E_G_Qs_Qc'])==value['upper']<2**64-1;sums+=1
            for v in value.values():inspect(v)
        elif isinstance(value,list):
            for v in value:inspect(v)
    inspect(union);assert sums==17
    protocol=read(base/'protocol.json');assert protocol['status']=='PASS_PRODUCTION_TERRAIN_UNION_PACKET_LIFECYCLE_AND_PRICE'
    cases={c['id']:c for c in protocol['cases']};assert set(cases)=={'P01','P02','P03','P04_SYNC','P04_SAVE','P04','P05'} and all(c['passed'] for c in cases.values())
    assert cases['P01']['detail']['altered_packet_controls']==10
    p=cases['P02']['detail'];assert p['passive_queries']==8 and p['query_allocations']==0 and p['vertical_preallocation_queries']==8 and p['vertical_query_allocations']==0 and p['loaded_only_supported']
    p=cases['P03']['detail'];assert p['worker_install_queries']==8*p['worker_install_witnesses']>0 and p['retired_pool_actual_outputs']==2 and p['retired_passive_queries']==8 and p['query_allocations']==0 and p['last_owner_retires'] and p['missing_plan_not_zero']
    assert cases['P04_SYNC']['detail']['passive_queries']>0 and cases['P04_SYNC']['detail']['query_allocations']==0
    assert len(cases['P04_SAVE']['detail'])==2 and all(r['passive_queries']==8 and r['query_allocations']==0 and r['silent_automatic_retry'] and r['original_data_preserved'] for r in cases['P04_SAVE']['detail'])
    layout=protocol['layout'];assert layout['union_source_bytes']==2696 and layout['session_bytes']==1960 and layout['worker_admitted_summary_bytes']==96 and layout['new_owned_fields']==0 and layout['new_heap_owners']==0
    owned=layout['owned_layout'];assert owned['world_bytes']==19752 and owned['manager_bytes']==1064 and owned['block_world_bytes']==1616 and owned['record_payload_bytes']==240
    routes=execution['unit_routes'];assert len(routes)==19
    for name in routes:
        assert read(base/(name+'.json'))['status']!='FAIL';reference(base/(name+'.json'))
    for name in routes+['desktop']:
        assert read(base/(name+'.outcome.json'))['exit_code']==0
        for suffix in ['.outcome.json','.stdout','.stderr']:reference(base/(name+suffix))
    assert read(base/'unit-build.outcome.json')['exit_code']==0
    validate_record(read(base/'release-provenance.json'),source,base/'tested-Cubatarium.exe')
    assert hashlib.sha256((base/'tested-world_owned_storage_test.exe').read_bytes()).hexdigest()==execution['unit_exe_sha256']
    for p in [contract_path,header,ROOT/'src/Test/TerrainUnionProtocolFixture.h',base/'registration.json',base/'execution.json',base/'execute.py',base/'unit-build.log',base/'unit-build.outcome.json',base/'release-provenance.json',base/'tested-world_owned_storage_test.exe',base/'tested-Cubatarium.exe',Path(__file__)]:reference(p)
    report={'status':'PASS_PRODUCTION_TERRAIN_ADMITTED_UNION_SOURCE','source_sha256':source['sha256'],'refs':refs,'layout':layout,'actual_sums_checked':sums,'production_terrain_source_ready':True,'five_source_join_complete':False,'C08_complete':False,'K02_complete':False,'full_S0_S6_complete':False,'note':'Source matches candidate before actual cold allocations;old writer/admission/queue paths unchanged. Save recovery attempt counts retained exactly,without claiming all recovery code allocates0.'}
    with (base/'verification.json').open('x',encoding='utf-8') as out:json.dump(report,out,indent=2);out.write('\n')
    print(json.dumps({'status':report['status'],'refs':len(refs),'actual_sums_checked':sums}))

if __name__=='__main__':main()
