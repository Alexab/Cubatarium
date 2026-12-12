"""Exact generation-plan text inputs;full terrain/five-source union remains open."""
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
    contract_path=ROOT/'docs/streaming/S4_02_M06_K02_CREATOR_C08_TEXT_KEYS_CONTRACT_2026_12_12.json';contract=read(contract_path)
    old={};current={}
    for r in contract['preimages']:
        p=Path(r['path']);data=p.read_bytes();assert len(data)==r['bytes'] and hashlib.sha256(data).hexdigest()==r['sha256']
        name=p.as_posix().split('/preimages/',1)[1];old[name]=p.read_text(encoding='utf-8-sig');current[name]=(ROOT/name).read_text(encoding='utf-8-sig');reference(p);reference(ROOT/name)
    cpp=current['src/World/Core/WorldCooperativeOps.cpp'];before=old['src/World/Core/WorldCooperativeOps.cpp']
    # Actual generation/admission/consumer functions are byte-for-byte identical.
    for signature in ['void UWorldCooperativeSession::InitGenerationGrid(', 'bool UWorldCooperativeSession::AdvanceParallelGeneration(', 'bool UWorldCooperativeSession::AdvanceGeneration(']:
        assert function(cpp,signature)==function(before,signature),signature
    reset=function(cpp,'void UWorldCooperativeSession::ResetForOperation(')
    assert reset.replace('  InvalidateGenerationPlanSource();\n  for(auto &key:Gen.PlanTextKeys)std::string{}.swap(key);\n','')==function(before,'void UWorldCooperativeSession::ResetForOperation(')
    getter=function(cpp,'CooperativeTerrainGenerationPlanSource UWorldCooperativeSession::ReadTerrainGenerationPlanSource(')
    assert getter.count('SameGenerationPlanText(')==2
    for forbidden in ['GetWorldGenWriteExtents','PublishGenerationPlanText','ReadUnscheduledGridInputSource']:assert forbidden not in getter
    assert 'std::array<std::string,4> next{settings.SeedText,settings.WorldGenPackId,settings.WorldGenPresetId,label};' in cpp and 'keys.swap(next);' in cpp
    assert 'if(SameGenerationPlanText(keys,settings,label))return;' in cpp
    header=current['src/World/Core/WorldCooperativeOps.h'];assert 'std::array<std::string,4> PlanTextKeys;' in header and 'for(const auto &key:Gen.PlanTextKeys)out.CallerText(key);' in header
    capture=current['src/World/Core/CooperativeTerrainGenerationPlanSource.h'];assert 'std::string' not in capture
    assert 'WorldgenOwnerPackId!=content.Pack->Id' not in cpp
    # Preserve the exact old producer and physical queue implementation.
    baseline=ROOT/'build/desktop-msvc/s4-blockmerge-source/n14-m06-k02-creator-c08-text-baseline-r2';baseline_source=read(baseline/'source.json')
    for name in ['src/WorldGen/Core/PipelineChunkPopulator.cpp','src/WorldGen/Core/CooperativePopulateDispatch.h','src/World/Chunks/ChunkLoadScheduler.cpp','src/World/Chunks/GenerationColumnSourcePublication.h']:
        assert hashlib.sha256((ROOT/name).read_bytes()).hexdigest()==baseline_source['files'][name];reference(ROOT/name)
    diagnostic=read(baseline/'baseline.json');assert diagnostic['status']=='EXPECTED_STALE_TEXT_KEY_DIAGNOSTIC'
    assert diagnostic['direct_stale_cache_observed'] and diagnostic['worker_stale_cache_observed'] and diagnostic['actual_expanded_direct_upper']==63
    p=baseline/'baseline-TerrainGridTextKeysFixture.h';assert hashlib.sha256(p.read_bytes()).hexdigest()==baseline_source['files']['src/Test/TerrainGridTextKeysFixture.h']
    for name in ['source.json','baseline.json','baseline-TerrainGridTextKeysFixture.h','unit-build.log','unit-build.outcome.json','tested-world_owned_storage_test.exe']:reference(baseline/name)
    result=read(base/'text.json');assert result['status']=='PASS_EXACT_TEXT_KEYS_DIRECT_WORKER_REFUSAL_AND_PRICE'
    assert result['direct_change_rejected'] and result['worker_change_rejected'] and result['passive_queries']==40 and result['worker_query_allocations']==0
    assert len(result['direct_fields'])==4 and all(c['expanded_upper']==63 and c['query_allocations']==0 for c in result['direct_fields'])
    assert result['worker_fields']==[0,1,2]
    assert result['copy_refusals']==[{'cutoff':i,'attempts':i+1} for i in range(4)]
    layout=result['layout'];assert layout['text_key_fixed_bytes']==128 and layout['capture_bytes']==536 and layout['source_bytes']==664 and layout['session_bytes']==1944
    assert sum(layout['all_long_requests'])==layout['all_long_bytes'] and all(n>5000 for n in layout['all_long_requests']) and layout['reset_text_bytes']==0
    grid=read(base/'grid.json');assert grid['status']=='PASS_REAL_UNSCHEDULED_GRID_SOURCE_FULL_TERRAIN_UNION_OPEN'
    assert len(grid['cases'])==7 and all(c['passed'] for c in grid['cases']) and grid['layout']['session_bytes']==1944
    for name in execution['unit_routes']:
        assert read(base/(name+'.json'))['status']!='FAIL';reference(base/(name+'.json'))
    for name in execution['unit_routes']+['desktop']:
        assert read(base/(name+'.outcome.json'))['exit_code']==0
        for suffix in ['.outcome.json','.stdout','.stderr']:reference(base/(name+suffix))
    assert read(base/'unit-build.outcome.json')['exit_code']==0
    validate_record(read(base/'release-provenance.json'),source,base/'tested-Cubatarium.exe')
    assert hashlib.sha256((base/'tested-world_owned_storage_test.exe').read_bytes()).hexdigest()==execution['unit_exe_sha256']
    for p in [contract_path,base/'registration.json',base/'execution.json',base/'execute.py',base/'unit-build.log',base/'unit-build.outcome.json',base/'release-provenance.json',base/'tested-world_owned_storage_test.exe',base/'tested-Cubatarium.exe',ROOT/'src/Test/TerrainGridTextKeysFixture.h',Path(__file__)]:reference(p)
    reference(ROOT/'docs/streaming/S4_02_M06_K02_CREATOR_C08_TEXT_KEYS_REVIEW_2026_12_12.json')
    report={'status':'PASS_EXACT_UNSCHEDULED_GRID_TEXT_KEYS','source_sha256':source['sha256'],'refs':refs,'layout':layout,'text_keys_complete':True,'grid_registered_controls_pass':True,'full_terrain_union_complete':False,'C08_complete':False,'K02_complete':False,'full_S0_S6_complete':False}
    with (base/'verification.json').open('x',encoding='utf-8') as out:json.dump(report,out,indent=2);out.write('\n')
    print(json.dumps({'status':report['status'],'refs':len(refs)}))

if __name__=='__main__':main()
