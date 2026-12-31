"""Verify unscheduled generation input;does not qualify the full terrain union."""
import hashlib
import json
from pathlib import Path
import sys

ROOT=Path(__file__).resolve().parents[3]
sys.path.insert(0,str(ROOT/'tools'))
from engine_build_provenance import source_snapshot,validate_record

def read(path):return json.loads(path.read_text(encoding='utf-8-sig'))

def main():
    base=Path(sys.argv[1]).resolve()
    contract_path=ROOT/'docs/streaming/S4_02_M06_K02_CREATOR_C08_UNSCHEDULED_GRID_CONTRACT_2026_12_12.json'
    contract=read(contract_path);source=source_snapshot(ROOT)
    assert read(base/'registration.json')['source']==source
    execution=read(base/'execution.json');assert execution['source_frozen'] and execution['source_sha256']==source['sha256']
    refs=[];old={};current={}
    def reference(path):
        data=path.read_bytes();refs.append({'path':str(path),'bytes':len(data),'sha256':hashlib.sha256(data).hexdigest()})
    for ref in contract['preimages']:
        path=Path(ref['path']);data=path.read_bytes()
        assert len(data)==ref['bytes'] and hashlib.sha256(data).hexdigest()==ref['sha256']
        name=path.as_posix().split('/preimages/',1)[1]
        old[name]=path.read_text(encoding='utf-8-sig');current[name]=(ROOT/name).read_text(encoding='utf-8-sig')
        reference(path);reference(ROOT/name)
    name='src/World/Core/WorldCooperativeOps.cpp';text=current[name]
    start=text.index('namespace\n{\nbool SameGenerationPlanRect');end=text.index('void UWorldCooperativeSession::InitGenerationGrid(',start)
    new=text[start:end];text=text[:start]+text[end:]
    for line in ['#include "WorldGen/Core/SettingsTextBudget.h"\n','  InvalidateGenerationPlanSource();\n','  if(!world.GetProceduralSettings().AsyncChunkGeneration)PublishGenerationPlanSource(world);\n','  PublishGenerationPlanSource(world,&settings);\n','  PublishGenerationPlanSource(world);\n']:
        assert text.count(line)==1,(line,text.count(line));text=text.replace(line,'')
    assert text==old[name],'generation cursors/queue/consumer must remain exact'
    getter=new[new.index('CooperativeTerrainGenerationPlanSource UWorldCooperativeSession::ReadTerrainGenerationPlanSource'):]
    for forbidden in ['GetWorldGenWriteExtents','ReadUnscheduledGridInputSource','PublishGenerationPlanSource','ReadQueuedInputSource(']:assert forbidden not in getter
    assert 'InspectRetainedStorageForWorld(true,&world)' in getter and 'owner_pack_label' in getter
    name='src/WorldGen/Core/PipelineChunkPopulator.cpp';text=current[name]
    begin=text.index('{return ReadQueuedInputSourceImpl(request,true);}')
    end=text.index('\n{\n  try',begin)
    text=text[:begin]+text[end+1:]
    text=text.replace('if(column_cave_gate&&settings.EnableCaves&&','if(settings.EnableCaves&&')
    assert text==old[name],'original per-request reader and Populate must remain exact'
    result=read(base/'grid.json');assert result['status']=='PASS_REAL_UNSCHEDULED_GRID_SOURCE_FULL_TERRAIN_UNION_OPEN'
    cases={c['id']:c for c in result['cases']};assert set(cases)=={f'G{i:02}' for i in range(1,8)} and all(c['passed'] for c in cases.values())
    assert cases['G01']['detail']['upper']==49 and cases['G01']['detail']['rows']==9409
    assert cases['G02']['detail']['allocations']==0 and cases['G02']['detail']['remaining']==9408
    assert 0<cases['G04']['detail']['remaining']<49 and cases['G04']['detail']['physical_outputs']>0
    layout=result['layout'];assert layout['session_bytes']==1280+layout['capture_bytes'] and layout['new_heap_owners']==0
    for name in execution['unit_routes']:
        assert read(base/(name+'.json'))['status']!='FAIL';reference(base/(name+'.json'))
    for name in execution['unit_routes']+['desktop']:
        assert read(base/(name+'.outcome.json'))['exit_code']==0
        for suffix in ['.outcome.json','.stdout','.stderr']:reference(base/(name+suffix))
    validate_record(read(base/'release-provenance.json'),source,base/'tested-Cubatarium.exe')
    assert hashlib.sha256((base/'tested-world_owned_storage_test.exe').read_bytes()).hexdigest()==execution['unit_exe_sha256']
    for path in [contract_path,base/'registration.json',base/'execution.json',base/'execute.py',base/'release-provenance.json',base/'tested-world_owned_storage_test.exe',base/'tested-Cubatarium.exe',ROOT/'src/World/Core/CooperativeTerrainGenerationPlanSource.h',ROOT/'src/Test/TerrainUnscheduledGridFixture.h',Path(__file__)]:reference(path)
    report={'status':'PASS_SCOPED_UNSCHEDULED_GRID_G01_G07','source_sha256':source['sha256'],'layout':layout,'refs':refs,'G08_release_regression':True,'full_terrain_union_complete':False,'C08_complete':False,'K02_complete':False,'full_S0_S6_complete':False}
    with (base/'verification.json').open('x',encoding='utf-8') as output:json.dump(report,output,indent=2);output.write('\n')
    print(json.dumps({'status':report['status'],'refs':len(refs)}))

if __name__=='__main__':main()
