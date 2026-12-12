"""Verify complete generation-grid inputs;not the full terrain/five-source union."""
import hashlib
import json
from pathlib import Path
import re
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
    contract_path=ROOT/'docs/streaming/S4_02_M06_K02_CREATOR_C08_CONFIG_BINDING_CONTRACT_2026_12_12.json';contract=read(contract_path)
    old={};current={}
    for r in contract['preimages']:
        p=Path(r['path']);data=p.read_bytes();assert len(data)==r['bytes'] and hashlib.sha256(data).hexdigest()==r['sha256']
        name=p.as_posix().split('/preimages/',1)[1];old[name]=p.read_text(encoding='utf-8-sig');current[name]=(ROOT/name).read_text(encoding='utf-8-sig');reference(p);reference(ROOT/name)
    cpp=current['src/World/Core/WorldCooperativeOps.cpp'];before=old['src/World/Core/WorldCooperativeOps.cpp']
    # Strip exactly the new fixed key and ref checks to recover prior production.
    body=function(cpp,'std::array<uint32_t,4> GenerationPlanConfiguration(')
    projected=cpp.replace(body+'\n','')
    projected=projected.replace('      capture.configuration=GenerationPlanConfiguration(*actual);\n','')
    projected=projected.replace('         &actual->GetContext().World!=&world.BlockWorld||&actual->GetContext().Registry!=world.BlockRegistry.get()||\n         out.capture.configuration!=GenerationPlanConfiguration(*actual)||\n','')
    projected=projected.replace('&&a.configuration==b.configuration','')
    assert projected==before,'actual generation/admission/owner/consumer/text/reset paths must remain exact'
    declarations=function(current['src/WorldGen/Pipelines/ComposableWorldGenerator.h'],'struct ComposableWorldGenConfig')
    fields=re.findall(r'^  (?:ComposableTerrainMode|HeightPreset|bool) (\w+)\{',declarations,re.M)
    key_fields=re.findall(r'config\.(\w+)',body)
    assert len(fields)==18 and set(fields)==set(key_fields) and len([n for n in fields if n not in ['TerrainMode','HeightPreset']])==16
    assert 'flags|=uint32_t(fields[i])<<i' in body and 'actual.GetStageMask().Bits' in body
    assert 'sizeof(config.TerrainMode)==sizeof(uint32_t)&&sizeof(config.HeightPreset)==sizeof(uint32_t)' in body
    getter=function(cpp,'CooperativeTerrainGenerationPlanSource UWorldCooperativeSession::ReadTerrainGenerationPlanSource(')
    for forbidden in ['GetWorldGenWriteExtents','PublishGenerationPlanText','ReadUnscheduledGridInputSource']:assert forbidden not in getter
    assert getter.count('SameGenerationPlanText(')==2 and 'GenerationPlanConfiguration(*actual)' in getter
    assert '&actual->GetContext().World!=&world.BlockWorld' in getter and '&actual->GetContext().Registry!=world.BlockRegistry.get()' in getter
    for token in ['capture.environment.Same','SameGenerationPlanContent','resolved_revision','capture.objects','capture.settings','InspectRetainedStorageForWorld','out.patch','out.direct_rows','out.worker_rows','out.epoch','out.frame','out.manager_revision']:
        assert token in getter,token
    capture=current['src/World/Core/CooperativeTerrainGenerationPlanSource.h'];assert 'std::array<uint32_t,4> configuration{};' in capture and 'std::string' not in capture
    baseline=ROOT/'build/desktop-msvc/s4-blockmerge-source/n14-m06-k02-creator-c08-config-binding-baseline-r1';baseline_source=read(baseline/'source.json')
    for name in ['src/WorldGen/Core/PipelineChunkPopulator.cpp','src/WorldGen/Core/CooperativePopulateDispatch.h','src/World/Chunks/ChunkLoadScheduler.cpp','src/World/Chunks/GenerationColumnSourcePublication.h','src/WorldGen/Pipelines/WorldGenStageRunner.cpp']:
        assert hashlib.sha256((ROOT/name).read_bytes()).hexdigest()==baseline_source['files'][name];reference(ROOT/name)
    diagnostic=read(baseline/'baseline.json');assert diagnostic['status']=='EXPECTED_CONFIGURATION_MASK_AND_CONTEXT_BINDING_DIAGNOSTIC'
    assert all(diagnostic[n] for n in ['same_address_config_stale','mask_stale','foreign_world_stale','foreign_registry_stale']) and diagnostic['expanded_upper']==63
    p=baseline/'baseline-TerrainGridConfigurationFixture.h';assert hashlib.sha256(p.read_bytes()).hexdigest()==baseline_source['files']['src/Test/TerrainGridConfigurationFixture.h']
    for name in ['source.json','baseline.json','baseline-TerrainGridConfigurationFixture.h','unit-build.log','unit-build.outcome.json','tested-world_owned_storage_test.exe']:reference(baseline/name)
    result=read(base/'config.json');assert result['status']=='PASS_EXACT_CONFIG_MASK_WORLD_REGISTRY_GRID_BINDING'
    assert all(result['cases'].values()) and set(result['cases'])=={f'Y{i:02}' for i in range(1,7)}
    assert all(result[n] for n in ['config_rejected','mask_rejected','foreign_world_rejected','foreign_registry_rejected'])
    assert result['configuration_fields_checked']==18 and result['stage_bits_checked']==32 and result['passive_queries']==8 and result['query_allocations']==0 and result['passive_provider_calls']==0
    layout=result['layout'];assert layout['configuration_key_bytes']==16 and layout['capture_bytes']==552 and layout['source_bytes']==680 and layout['session_bytes']==1960 and layout['new_heap_owners']==0
    text=read(base/'text.json');assert text['status']=='PASS_EXACT_TEXT_KEYS_DIRECT_WORKER_REFUSAL_AND_PRICE' and text['passive_queries']==40 and text['worker_query_allocations']==0
    assert text['copy_refusals']==[{'cutoff':i,'attempts':i+1} for i in range(4)] and text['layout']['reset_text_bytes']==0 and text['layout']['session_bytes']==1960
    grid=read(base/'grid.json');assert grid['status']=='PASS_REAL_UNSCHEDULED_GRID_SOURCE_FULL_TERRAIN_UNION_OPEN' and len(grid['cases'])==7 and all(c['passed'] for c in grid['cases']) and grid['layout']['session_bytes']==1960
    routes=execution['unit_routes'];assert len(routes)==16
    for name in routes:
        assert read(base/(name+'.json'))['status']!='FAIL';reference(base/(name+'.json'))
    for name in routes+['desktop']:
        assert read(base/(name+'.outcome.json'))['exit_code']==0
        for suffix in ['.outcome.json','.stdout','.stderr']:reference(base/(name+suffix))
    assert read(base/'unit-build.outcome.json')['exit_code']==0
    validate_record(read(base/'release-provenance.json'),source,base/'tested-Cubatarium.exe')
    assert hashlib.sha256((base/'tested-world_owned_storage_test.exe').read_bytes()).hexdigest()==execution['unit_exe_sha256']
    for p in [contract_path,base/'registration.json',base/'execution.json',base/'execute.py',base/'unit-build.log',base/'unit-build.outcome.json',base/'release-provenance.json',base/'tested-world_owned_storage_test.exe',base/'tested-Cubatarium.exe',ROOT/'src/Test/TerrainGridConfigurationFixture.h',Path(__file__)]:reference(p)
    report={'status':'PASS_COMPLETE_UNSCHEDULED_GRID_INPUT_BINDING','source_sha256':source['sha256'],'refs':refs,'layout':layout,'unscheduled_grid_complete':True,'full_terrain_union_complete':False,'C08_complete':False,'K02_complete':False,'full_S0_S6_complete':False}
    with (base/'verification.json').open('x',encoding='utf-8') as out:json.dump(report,out,indent=2);out.write('\n')
    print(json.dumps({'status':report['status'],'refs':len(refs)}))

if __name__=='__main__':main()
