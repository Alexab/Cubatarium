"""Verify a real missing terrain input join without widening accepted component scope."""
import copy,hashlib,json,sys
from pathlib import Path
R=Path(__file__).resolve().parents[3];H=R/'build/desktop-msvc/s4-blockmerge-source';B=H/'n14-m06-k02-terrain-coverage-r1'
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
def observation(v):
    assert v['status']=='OBSERVED_EXPECTED_TERRAIN_COMPONENT_SCOPE_COUNTEREXAMPLE' and 'exception' not in v and v['numeric_components_complete']==4 and not v['K02_complete'] and not v['M06_complete']
    d=v['detail'];assert 0<d['handoff_before']<=4096 and d['handoff_after']==d['handoff_before']
    n=d['pending_prefab_voxels_before_writes'];assert n==d['handoff_before']+1
    assert all(d[k]==n for k in ('actual_placed','actual_values','actual_terrain_guards','actual_resident_columns','direct_after')) and d['direct_before']==0
    assert d['prewrite_queries']==8 and d['query_allocations']==0 and d['immutable_input_preserved'] and d['expected_handoff_scope_counterexample'] and not d['whole_terrain_bound_qualified']
def main():
    assert not (B/'verification.json').exists();s=read(B/'summary.json');ref(B/'summary.json');reg=linked(s['registration']);linked(reg['contract']);assert ref(reg['driver']['path'])==reg['driver']
    current=source_snapshot(R);assert reg['source']==current
    process(read(B/'build/outcome.json'));ref(B/'build/outcome.json');assert ref(s['executable']['path'])==s['executable']
    assert len(s['rows'])==1 and s['rows'][0]['id']=='terrain-coverage';row=s['rows'][0];process(linked(row['outcome']));v=linked(row['raw']);observation(v)
    # All production compile inputs are identical to the accepted four-source checkpoint.
    prior=reg['prior_source'];changes={p for p in set(prior['files'])|set(current['files']) if prior['files'].get(p)!=current['files'].get(p)}
    assert changes=={'src/Test/CooperativeTerrainLifecycleSourceFixture.h','src/Test/WorldOwnedStorageTest.cpp','src/Test/ColumnTerrainBoundCoverageFixture.h'}
    for p in changes:ref(R/p)
    # Exact sources establish component scope and actual default writer routing.
    files=['src/World/Streaming/CooperativeTerrainHandoffSource.h','src/World/Streaming/DirectTerrainWorldSource.h','src/World/Streaming/DirectTerrainWorldSource.cpp','src/World/Streaming/WorldStreaming.cpp','src/World/Chunks/TerrainIngressSource.h','src/World/Objects/ObjectUtil.cpp','src/World/Objects/ObjectLibrary.h','src/World/Chunks/ChunkManager.cpp']
    texts={}
    for p in files:
        assert current['files'][p]==prior['files'][p];ref(R/p);texts[p]=(R/p).read_text(encoding='utf-8')
    handoff=texts[files[0]];a=handoff.index('std::optional<uint64_t> ColumnsUpper()');body=handoff[a:]
    for token in ('ingress.ColumnsUpper()','admission.ordinary_threshold','io.IoOwnerColumnsUpper()','input.InputColumnsUpper()','direct.ColumnsUpper()','worker.OutputColumnsUpper()','generation.source.columns_sum'):assert token in body
    assert 'creation.ColumnsUpper()' not in body and 'DirectTerrainWorldSource' not in handoff
    direct=texts[files[1]];assert 'return Complete()?creation.ColumnsUpper():std::nullopt;' in direct
    assert 'peer_handoff_complete' not in direct[direct.index('bool Complete()'):direct.index('bool Same(')]
    obj=texts[files[5]];a=obj.index('ObjectPlacementStats PlaceObjectAt(');z=obj.index('std::vector<glm::ivec3> BreakUnsupportedBlocksAbove',a);body=obj[a:z]
    for token in ('for (const auto &voxel : object.voxels)','if (writeVoxel)','writeVoxel(worldPos, blockId)','world.SetBlock(worldPos, blockId)'):assert token in body
    assert 'RecordTerrainIngress' not in body and 'CanAdmitTerrainColumn' not in body
    fixture=(R/'src/Test/ColumnTerrainBoundCoverageFixture.h').read_text(encoding='utf-8')
    assert fixture.index('future_default_call_upper=input->voxels.size()')<fixture.index('const auto placed=PlaceObjectAt(')
    assert 'const std::shared_ptr<const WorldObjectDefinition> input=authored;authored.reset();' in fixture
    assert 'PlaceObjectAt(w.BlockWorld,*w.BlockRegistry,*input,anchor,false)' in fixture
    canonical=read(B/'canonical-summary.json');ref(B/'canonical-summary.json');process(linked(canonical['outcome']),2400)
    assert ref(canonical['executable']['path'])==canonical['executable'];provenance=linked(canonical['provenance']);validate_record(provenance,current,Path(canonical['executable']['path']));validate_record(provenance,current,R/'bin/Cubatarium.exe')
    controls=[]
    for name in ('promoted-fifth-source','lost-prefab-input','lost-written-data','missing-terrain-guard','allocation-in-passive-query','false-whole-terrain-bound'):
        bad=copy.deepcopy(v);d=bad['detail']
        if name=='promoted-fifth-source':bad['numeric_components_complete']=5
        elif name=='lost-prefab-input':d['pending_prefab_voxels_before_writes']=d['handoff_before']
        elif name=='lost-written-data':d['actual_values']-=1
        elif name=='missing-terrain-guard':d['actual_terrain_guards']-=1
        elif name=='allocation-in-passive-query':d['query_allocations']=1
        else:d['whole_terrain_bound_qualified']=True
        try:observation(bad)
        except AssertionError:controls.append(dict(id=name,expected_rejection=True))
        else:raise AssertionError(name)
    result=dict(status='VERIFIED_ACTUAL_TERRAIN_COMPONENT_COVERAGE_GAP',references=list(refs.values()),negative_reader_controls=controls,
                observation=v['detail'],source_sha256=current['sha256'],production_changes=0,numeric_components_complete=4,K02_complete=False,M06_complete=False,N13_reopened=False,
                next_action='Bind actual pending direct producer input ownership before terrain admission. Real default prefab call upper is its held immutable input voxel count before writes;this is not all future calls. Add real caller admission/context,explicit callback target provenance and other direct creator closures,then join predecessor+N09/N12/installed N13. Accepted N13 data/lifecycle behavior stays accepted;no repeated full audit or new quota.')
    (B/'verification.json').write_text(json.dumps(result,indent=2)+'\n',encoding='utf-8');print(json.dumps({k:result[k] for k in ('status','production_changes','numeric_components_complete')}))
if __name__=='__main__':main()
