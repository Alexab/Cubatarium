"""Measured same-size context metadata,actual public roots and unchanged installed semantics."""
import copy,hashlib,json,subprocess,sys
from pathlib import Path
R=Path(__file__).resolve().parents[3];H=R/'build/desktop-msvc/s4-blockmerge-source';B=H/'n14-m06-k02-creator-context-r4';P=H/'n14-m06-k02-creator-context-r1';L=H/'n14-m06-k02-creator-layout-r1'
sys.path.insert(0,str(R/'tools'))
from engine_build_provenance import source_snapshot,validate_record
refs={}
def read(p):return json.loads(Path(p).read_text(encoding='utf-8-sig'))
def ref(p):
    p=Path(p);b=p.read_bytes();v=dict(path=str(p),bytes=len(b),sha256=hashlib.sha256(b).hexdigest());refs[str(p)]=v;return v
def linked(v):assert ref(v['path'])==v;return read(v['path'])
def process(v,limit=1200):
    assert v['exit_code']==0 and not v['timeout'] and 0<v['seconds']<=limit
    assert ref(v['stdout']['path'])==v['stdout'] and ref(v['stderr']['path'])==v['stderr']
def stage(folder):
    s=read(folder/'summary.json');ref(folder/'summary.json');reg=linked(s['registration']);linked(reg['contract']);assert ref(reg['driver']['path'])==reg['driver']
    assert ref(s['executable']['path'])==s['executable'];process(read(folder/'build/outcome.json'));ref(folder/'build/outcome.json');rows={}
    for row in s['rows']:
        process(linked(row['outcome']));rows[row['id']]=linked(row['raw'])
    return reg,rows
def context(v,complete=True):
    assert v['status']=='PASS_CREATOR_CONTEXT_CORE_PUBLIC_ONLY_OTHER_PRODUCERS_OPEN' and 'exception' not in v and v['numeric_components_complete']==4 and not v['K02_complete'] and not v['M06_complete']
    expected=['A01','A02','A03','A04']+(['A05'] if complete else [])
    assert [x['id'] for x in v['cases']]==expected and all(x['passed'] for x in v['cases'])
    a,b,c,d=[x['detail'] for x in v['cases'][:4]]
    assert all(a[k] for k in ('nested_exception_parent_restored','clear_old_scope_retired','revision_exhaustion_rejected','epoch_exhaustion_rejected'))
    assert [a[k] for k in ('state_bytes','source_bytes','scope_stack_bytes')]==[40,72,24]
    assert b==dict(actual_public_cold_witnesses=1,passive_queries=8,query_allocations=0,actual_refusal_and_retry=True,existing_column_new_slice_supported=True,active_scope_retired=True)
    assert all(c.values()) and all(d[k] for k in ('actual_air_preallocation_refusal','actual_air_retry','raw_air_context_rejected','installed_semantics_preserved')) and d['actual_air_installed_upper']==2
    if complete:
        assert a['pending_unsupported_ancestor_preserved']
        e=v['cases'][4]['detail'];assert e['actual_public_prefab_witnesses']==1 and all(e[k] for k in ('prefab_context_before_allocation','immutable_input_not_retained','no_streamer_actual_write_preserved','no_streamer_context_unsupported','scopes_retired'))
def main():
    assert not (B/'verification.json').exists();base,br=stage(L);pilot,pr=stage(P);reg,rows=stage(B);source=source_snapshot(R);assert reg['source']==source
    F=H/'n14-m06-k02-creator-context-r2';failed=read(F/'registration.json');ref(F/'registration.json')
    assert ref(F/'fixture.h')['sha256']==failed['source']['files']['src/Test/TerrainCreatorContextFixture.h']
    raw=read(F/'context/raw.json');ref(F/'context/raw.json');assert raw['status']=='FAIL' and raw['exception']=='actual no-streamer PUBLIC write preserves data but cannot invent admission context' and [x['id'] for x in raw['cases']]==['A01','A02','A03','A04']
    ref(R/'docs/streaming/S4_02_M06_K02_CREATOR_CONTEXT_FIXTURE_ADDENDUM_2026_12_12.json')
    context(pr['context'],False);context(rows['context']);assert set(rows)=={'context','layout','public','original-creation','original-direct'}
    assert br['layout']==pr['layout']==rows['layout']==rows['context']['layout']
    layout=rows['layout'];assert [layout[k] for k in ('state_bytes','source_bytes','manager_bytes','block_world_bytes','world_bytes','streamer_bytes','record_payload_bytes')]==[40,72,1056,1608,19744,1632,240]
    # Final ancestry correction repeats all affected routes on its own frozen production.
    assert {p for p in set(pilot['source']['files'])|set(source['files']) if pilot['source']['files'].get(p)!=source['files'].get(p)}=={'src/Test/TerrainCreatorContextFixture.h','src/World/Chunks/TerrainCreationSource.h'}
    assert set(pr)=={'context','layout','public','original-creation','original-direct'}
    for name in ('public','original-creation','original-direct'):
        v=rows[name];assert v['status'].startswith('PASS') and 'exception' not in v
        if 'cases' in v:assert all(x['passed'] for x in v['cases'])
        if 'boundary_checks' in v:assert v['boundary_checks']==[True,True,True]
    assert len(rows['public']['cases'])==6
    ref(R/'docs/streaming/S4_02_M06_K02_CREATOR_PUBLIC_WITNESS_ADDENDUM_2026_12_12.json')
    ref(R/'docs/streaming/S4_02_M06_K02_CREATOR_CONTEXT_NESTING_ADDENDUM_2026_12_12.json')
    # Frozen preimplementation layout stage versus final source.
    prior=base['source'];changes={p for p in set(prior['files'])|set(source['files']) if prior['files'].get(p)!=source['files'].get(p)}
    state='src/World/Chunks/TerrainCreationSource.h';manager='src/World/Chunks/ChunkManager.h';mcpp='src/World/Chunks/ChunkManager.cpp';world='src/World/Core/World.cpp';cli='src/Test/WorldOwnedStorageTest.cpp';fixture='src/Test/TerrainCreatorContextFixture.h'
    assert changes=={state,manager,mcpp,world,cli,fixture}
    def old(p):
        blob=subprocess.check_output(['git','show',base['head']+':'+p],cwd=R);versions=[v for v in (blob,blob.replace(b'\n',b'\r\n')) if hashlib.sha256(v).hexdigest()==prior['files'][p]];assert versions,p
        target=B/'prior-source'/p;target.parent.mkdir(parents=True,exist_ok=True)
        if target.exists():assert target.read_bytes()==versions[0]
        else:target.write_bytes(versions[0])
        ref(target);return blob.decode('utf-8').replace('\r\n','\n')
    before=old(state);text=(R/state).read_text(encoding='utf-8')
    legacy='  bool Complete() const noexcept\n  {return manager&&!clock.expired()&&epoch&&revision&&covered==3&&!overflow&&\n    declarations[0]<=UINT64_MAX-declarations[1];}\n  std::optional<uint64_t> ColumnsUpper() const noexcept\n  {return Complete()?std::optional<uint64_t>{declarations[0]+declarations[1]}:std::nullopt;}'
    assert legacy in before and legacy in text
    for token in ('uint8_t producer_mask{}','bool unscoped_cold_creation{}','ProducerContextCovered=0x80','if(new_horizontal)','else UnscopedCold=true','Producer=TerrainCreationProducerKind::None;ProducerMask=0;UnscopedCold=false','State->Epoch==Epoch','State->Overflow?TerrainCreationProducerKind::None:Previous'):assert token in text
    assert 'thread_local' not in text and 'make_shared' not in text and 'std::function' not in text
    text=(R/manager).read_text(encoding='utf-8');start=text.index('  friend class UWorld;');end=text.index('  void ResolveTerrainColumnRead(',start)
    assert text[:start]+text[end:]==old(manager)
    assert text.rfind('private:',0,start)>text.rfind('public:',0,start)
    current=(R/mcpp).read_text(encoding='utf-8');projection=current.replace('  out.producer_kind=TerrainCreation.GetProducer();\n  out.producer_mask=uint8_t(TerrainCreation.GetProducerMask()|TerrainCreationSource::ProducerContextCovered);\n  out.unscoped_cold_creation=TerrainCreation.HasUnscopedColdCreation();\n','')
    projection=projection.replace('TerrainCreation.Declare(TerrainCreationCell::DecodedAir,!HasResidentTerrainColumn({coord.x,0,coord.z}));','TerrainCreation.Declare(TerrainCreationCell::DecodedAir);').replace('TerrainCreation.Declare(TerrainCreationCell::Geometry,!HasResidentTerrainColumn({chunkCoord.x,0,chunkCoord.z}));','TerrainCreation.Declare(TerrainCreationCell::Geometry);')
    assert projection==old(mcpp)
    assert current.index('TerrainCreation.Declare(TerrainCreationCell::DecodedAir,')<current.index('auto field = MakeScopedShared<SectionLightField>();',current.index('bool UChunkManager::InstallLoadedAirSlice('))
    assert current.index('TerrainCreation.Declare(TerrainCreationCell::Geometry,')<current.index('if(BeforeChunkAllocation)')
    text=(R/world).read_text(encoding='utf-8')
    add='  {\n    const auto source=BlockWorld.GetChunkManager().BeginTerrainProducerInput(\n        GetFreeTerrainColumnsForEdit()?TerrainCreationProducerKind::PublicEdit:TerrainCreationProducerKind::Unsupported);\n    BlockWorld.SetBlock(blockPos, Id);\n  }'
    place='  const ObjectPlacementStats stats = [&] {\n    const auto source=BlockWorld.GetChunkManager().BeginTerrainProducerInput(\n        free?TerrainCreationProducerKind::PublicEdit:TerrainCreationProducerKind::Unsupported);\n    return PlaceObjectAt(BlockWorld, *BlockRegistry, *prefab, anchorWorldPos, true);\n  }();'
    projection=text.replace(add,'  BlockWorld.SetBlock(blockPos, Id);').replace(place,'  const ObjectPlacementStats stats =\n      PlaceObjectAt(BlockWorld, *BlockRegistry, *prefab, anchorWorldPos, true);').replace('  const auto free=GetFreeTerrainColumnsForEdit();\n  if (free && prefab->voxels.size() > *free)','  if (const auto free = GetFreeTerrainColumnsForEdit(); free && prefab->voxels.size() > *free)')
    assert projection==old(world) and text.count('BeginTerrainProducerInput(')==2
    text=(R/cli).read_text(encoding='utf-8');start=text.index('    if(argc==3&&std::string(argv[1])=="--terrain-creator-context")\n');end=text.index('    if(argc==3&&std::string(argv[1])=="--terrain-creator-source-layout")\n',start)
    projection=(text[:start]+text[end:]).replace('#include "Test/TerrainCreatorContextFixture.h"\n','')
    versions=[v for v in (projection.encode('utf-8'),projection.replace('\n','\r\n').encode('utf-8')) if hashlib.sha256(v).hexdigest()==prior['files'][cli]];assert versions
    target=B/'prior-source'/cli;target.parent.mkdir(parents=True,exist_ok=True)
    if target.exists():assert target.read_bytes()==versions[0]
    else:target.write_bytes(versions[0])
    ref(target)
    for p in changes:ref(R/p)
    for p in ('src/World/Core/World.h','src/World/Streaming/ColumnRecord.h','src/World/Streaming/ColumnRecordNodeLayout.h'):
        assert source['files'][p]==prior['files'][p];ref(R/p)
    # All three canonical receipts are archived; only the final one must match live bin.
    for folder,snap,live in ((L,base['source'],False),(P,pilot['source'],False),(B,source,True)):
        c=read(folder/'canonical-summary.json');ref(folder/'canonical-summary.json');process(linked(c['outcome']),2400);assert ref(c['executable']['path'])==c['executable']
        provenance=linked(c['provenance']);validate_record(provenance,snap,Path(c['executable']['path']))
        if live:validate_record(provenance,snap,R/'bin/Cubatarium.exe')
    controls=[]
    for case,key,value in [(0,'state_bytes',48),(0,'nested_exception_parent_restored',False),(1,'query_allocations',1),(1,'actual_refusal_and_retry',False),(2,'installed_semantics_preserved',False),(3,'raw_air_context_rejected',False),(4,'prefab_context_before_allocation',False),(4,'no_streamer_actual_write_preserved',False)]:
        bad=copy.deepcopy(rows['context']);bad['cases'][case]['detail'][key]=value
        try:context(bad)
        except AssertionError:controls.append(dict(case=case+1,operand=key,expected_rejection=True))
        else:raise AssertionError(key)
    result=dict(status='PASS_CREATOR_CONTEXT_CORE_AND_PUBLIC_ROOTS_ONLY',references=list(refs.values()),negative_reader_controls=controls,
                measured_layout_unchanged=layout,scope_stack_bytes=24,new_heap_owners=0,new_TLS_owners=0,new_per_record_fields=0,
                actual_context_cases=5,fresh_original_routes=['public6','N13-common','N13-direct'],source_sha256=source['sha256'],context_contract_phases_complete=['C01','C02','C03'],context_contract_phases_open=['C04','C05','C06','C07','C08'],numeric_components_complete=4,K02_complete=False,M06_complete=False,N14_complete=False)
    (B/'verification.json').write_text(json.dumps(result,indent=2)+'\n',encoding='utf-8');print(json.dumps({k:result[k] for k in ('status','actual_context_cases','scope_stack_bytes','numeric_components_complete')}))
if __name__=='__main__':main()
