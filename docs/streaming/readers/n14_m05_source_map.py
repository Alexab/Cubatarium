"""Freeze M05 producer/queue/owner/consumer navigation, not a producer bound."""
import copy
import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys

R=Path(__file__).resolve().parents[3];D=R/'docs/streaming';H=R/'build/desktop-msvc/s4-blockmerge-source';B=H/'n14-m05-source-map-r1'
sys.path.insert(0,str(R/'tools'))
from engine_build_provenance import source_snapshot
REFS={}
def ref(p):
    p=Path(p);b=p.read_bytes();v=dict(path=str(p),sha256=hashlib.sha256(b).hexdigest(),bytes=len(b));REFS[v['path']]=v;return v
def read(p):ref(p);return json.loads(Path(p).read_text(encoding='utf-8-sig'))
def verify(v):assert ref(v['path'])==v,v['path'];return Path(v['path'])
def linked(v):return read(verify(v))
def anchor(path,text):
    p=R/path;lines=p.read_text(encoding='utf-8').splitlines();hits=[i for i,line in enumerate(lines) if text in line]
    assert hits,(path,text)
    return dict(source=ref(p),text=text,lines=[i+1 for i in hits],context=[lines[max(0,i-1):i+3] for i in hits])
def validate(value):
    assert [x['id'] for x in value['rows']]==[f'R{i:02}' for i in range(1,8)]
    for row in value['rows']:
        for field in ('producer_input','owned_queue_or_state','consumer','coordinate_transforms','identity_and_lifecycle'):assert row[field]
        assert row['anchors'] and row['runtime_proven'] is False
        for item in row['anchors']:
            path=verify(item['source']);lines=path.read_text(encoding='utf-8').splitlines()
            assert item['lines']==[i+1 for i,line in enumerate(lines) if item['text'] in line]
    assert value['mapping_is_production_bound'] is False and value['whole_runtime_qualified'] is False
    assert len(value['unresolved_findings'])==3 and all(x['status']=='OPEN_REQUIRES_ACTUAL_CASE_OR_PROOF' for x in value['unresolved_findings'])


def main():
    assert not B.exists();B.mkdir()
    contract=read(D/'S4_02_M05_C01_SOURCE_FREEZE_CONTRACT_2026_12_11.json');snapshot=source_snapshot(R);assert snapshot['sha256']==contract['source_sha256']
    coord='src/World/Streaming/ChunkEmergeCoordinator.cpp';cache='src/Render/Mesh/ChunkMeshCache.cpp';relit='src/World/Core/MarkRelitInstall.cpp';service='src/World/Mesh/WorldMeshService.cpp';demand='src/World/Streaming/ChunkRenderDemand.cpp'
    specs=[
      ('R01','Real LitApplyPlan and relit_chunks/primary_grounds/bands; current chunk light fields and published predecessor','PendingLightBeforeMesh, ColumnRecords accepted intent/visual debt, cache refresh/dirty owners','ExecuteLitApplyPlan -> RequestPublishedLightRefresh or actual dirty/Flow FirstMesh admission -> normal mesh installation','WorldToChunk focus; signed horizontal distance; sea +/- block band and min/max expansion','Per UWorld input revision, ColumnRecord producer revision, mesh world epoch, chunk incarnation/light revision',[(relit,'void UWorld::ExecuteLitApplyPlan'),(relit,'void UWorld::MarkRelitChunksForMesh'),(relit,'RequestPublishedLightRefresh('),(relit,'EnqueueForWorld(*this')]),
      ('R02','Actual changed_input_chunks or dependent_chunk with geometry/light reason','PendingMeshDependencyInvalidations_ map and PendingStaleLightRemeshes_ set inside that cache','DrainMeshDependencyInvalidations retains while live, transfers to Dirty/RAA/worker or settles only current publication','Checked dependent XYZ offsets and inverse halo offset;26-signature published halo','RepairGuardWorld and current publication input proofs; chunk removal drops coordinate; world clear bumps capture epoch; pending-map clear is separate OPEN C05 observation',[(cache,'void UChunkMeshCache::QueueMeshDependencyInvalidations('),(cache,'void UChunkMeshCache::DrainMeshDependencyInvalidations('),(cache,'covered_by_existing_owner'),(cache,'settled_current')]),
      ('R03','Actual seamed normal/priority block interval and optional horizontal halo; fluid column invalidation','Dirty normal/priority owner and FluidSurfaceDirty keyed by exact coordinates','MarkDirty/MarkDirtyPriority and InvalidateFluidSurfaceForChunk -> normal CPU/GPU mesh/fluid work','ForEachSeamedRepairSlice normal/priority;ForEachHorizontalRepairColumn fluid; inverted interval empty; representable-key intersection','Per-world cache and unchanged reason/priority; actual RemoveChunk/RemoveColumn retire owning keys',[(service,'void UWorldMeshService::MarkTerrainChunkMeshDirtySeamed('),(service,'void UWorldMeshService::MarkTerrainChunkMeshDirtySeamedPriority('),(service,'ForEachSeamedRepairSlice('),(cache,'void UChunkMeshCache::InvalidateFluidSurfaceForColumn(')]),
      ('R04','Actual cache face-debt notification for a resident target and loaded/published peer','PendingFaceDebtRepairs_ front deque plus PendingFaceDebtRepairSet_ membership; demand debt remains producer','DrainFaceDebtRepairs -> pending-light recalculation or QueueMeshDependencyInvalidation before satisfying debt; original front survives bad_alloc','All6 target/peer offsets, second-level peer halo and world profile SliceBounds','ResetFaceDebtEpoch on capture epoch change; target missing or retired debt drops key; UWorldStreaming uniquely owns coordinator',[(coord,'void UChunkEmergeCoordinator::EnqueueFaceDebtRepair('),(coord,'void UChunkEmergeCoordinator::DrainFaceDebtRepairs('),(coord,'void UChunkEmergeCoordinator::ResetFaceDebtEpoch('),(coord,'Both the original front and its membership survive')]),
      ('R05','Approach overlay repair and first-drawable/coverage callbacks receive actual publisher coordinate','Exact XYZ SeaSeamRemeshCoalesceCols per frame, demand peer/overlay debt and accepted column record','Real callback -> producer-typed NoteFaceDebt/NoteFaceDebtSatisfied -> dirty/dependency remesh -> actual current successor','3 exact XYZ coalescing ingress sites;4 horizontal and2 vertical peers;focus distance and sea seam Y range','Stored callbacks use owning coordinator SoftDeferPolicy.world; actual chunk incarnations/coverage generation/light revision; BeginFrame clears only coalescing',[(coord,'SeaSeamRemeshCoalesceCols.insert(peer)'),(coord,'SeaSeamRemeshCoalesceCols.insert(n)'),(coord,'ColumnRecordProducerKind::CoordinatorNeighborDebt'),(coord,'Vertical shell dependencies')]),
      ('R06','Actual demand BindIdentity, published coverage and face/overlay generation inputs','ChunkRenderDemandRecord per exact XYZ; attempted mask and per-face peer incarnation/coverage/target-light tuple','CanBegin/TryBeginBoundaryOverlayRepair suppress unchanged attempt; NoteFaceDebtSatisfied checks required peer generation','6-bit face mask; exact coordinate identity; no packed alias','world_epoch/incarnation identity reset; RemoveGeometry preserves only existing light-sample lease; Remove/Clear retire demand keys',[(demand,'void UChunkRenderDemandStore::BindIdentity('),(demand,'bool UChunkRenderDemandStore::CanBeginBoundaryOverlayRepair('),(demand,'bool UChunkRenderDemandStore::TryBeginBoundaryOverlayRepair('),(demand,'void UChunkRenderDemandStore::RemoveGeometry('),(demand,'void UChunkRenderDemandStore::Clear()')]),
      ('R07','Real world replacement/column unload and final world-owned service destruction','UWorld uniquely owns MeshService/Streaming;Streaming uniquely owns EmergeCoordinator; each cache owns its queues','TryRetireTerrainWorkForWorldReplace/RetireWorld/cancel mesh+relight+IO -> BlockWorld.Clear/MarkAllDirty/demand+record clear; unload RemoveColumn; final destructors','Column slice bounds and signed remove loops still require C02 review; current coordinate alone never proves replacement identity','Same-object replacement differs from new UWorld ownership: capture epoch and weak input identity must distinguish old/new. Retarget/entry/quiesce/cancel/retry/final retirement actual joins remain C05',[( 'src/World/Core/World.cpp','bool UWorld::TryAbandonTerrainForWorldReplace()'),('src/World/Core/World.cpp','MeshService(std::make_unique<UWorldMeshService>())'),('src/World/Core/World.cpp','Streaming(std::make_unique<UWorldStreaming>())'),('src/World/Streaming/WorldStreaming.cpp',': EmergeCoordinator(std::make_unique<UChunkEmergeCoordinator>())'),(cache,'void UChunkMeshCache::RemoveChunk('),(cache,'void UChunkMeshCache::RemoveColumn('),(cache,'void UChunkMeshCache::MarkAllDirty()')])]
    rows=[]
    for ident,producer,owned,consumer,numeric,identity,anchors in specs:
        rows.append(dict(id=ident,producer_input=producer,owned_queue_or_state=owned,consumer=consumer,coordinate_transforms=numeric,identity_and_lifecycle=identity,anchors=[anchor(*a) for a in anchors],runtime_proven=False))
    # Complete navigation candidates in these two mapped producer files, not
    # a test-supplied producer count or an assertion all are already qualified.
    numeric=[];pattern=r'std::abs\([^()\n]*-[^()\n]*\)|(?:chunk_coord|coord|peer|n|hidden|target)\s*\+\s*(?:ChunkMeshFaceNeighborDelta\([^)]*\)|glm::ivec3\([^)]*\)|d)|(?:sea|band\.(?:min_y|max_y))\s*[-+]\s*(?:CHUNK_SIZE(?:\s*\*\s*2)?|1)'
    for path in (coord,relit):
        text=(R/path).read_text(encoding='utf-8')
        for m in re.finditer(pattern,text):numeric.append(dict(path=path,line=text[:m.start()].count('\n')+1,expression=m.group(),disposition='C02_REVIEW_REQUIRED_SOURCE_CANDIDATE'))
    assert len(numeric)>20
    text=(R/cache).read_text(encoding='utf-8');start=text.index('void UChunkMeshCache::MarkAllDirty()');end=text.index('\n}',start);clear=text[start:end]
    assert 'CaptureStore.BumpWorldEpoch();' in clear and 'PendingMeshDependencyInvalidations_.clear()' not in clear and 'PendingStaleLightRemeshes_.clear()' not in clear
    prior=read(H/'b05-c08-requirement-map-r1/map.json');assert [prior[k] for k in ('physical_count','runtime_count','gated_count')]==[42,30,12]
    assert all(x['supported_normal_cold_producer'] is False for x in prior['gated_rows'])
    accepted=read(D/'S4_02_M04_COMMITTED_ACCEPTANCE_2026_12_11.json');assert accepted['M04_complete']
    for key in ('committed_witness','verification'):verify(accepted[key])
    component_refs=[]
    for name in ('S4_02_N14_M05_EXACT_KEY_PROGRESS_2026_12_11.json','S4_02_M05_REPAIR_ARITHMETIC_PROGRESS_2026_12_11.json'):
        progress=read(D/name);verify(progress['verification']);component_refs.append(ref(D/name))
    result=dict(status='PASS_M05_C01_SOURCE_REVIEW_FREEZE_REQUIRES_COMMITTED_WITNESS',path='S4.02/A05/N14/M05/C01',source_sha256=snapshot['sha256'],contract=ref(D/'S4_02_M05_C01_SOURCE_FREEZE_CONTRACT_2026_12_11.json'),reader=ref(__file__),rows=rows,numeric_transform_candidates=numeric,prior_M04_receipt=ref(D/'S4_02_M04_COMMITTED_ACCEPTANCE_2026_12_11.json'),prior_B05_inventory=ref(H/'b05-c08-requirement-map-r1/map.json'),current_components=component_refs,mapping_is_production_bound=False,whole_runtime_qualified=False,unresolved_findings=[dict(id='F01',status='OPEN_REQUIRES_ACTUAL_CASE_OR_PROOF',finding='MarkAllDirty bumps world epoch without explicitly clearing two coordinate-only repair queues; test same-object clear/replacement before a runtime conclusion',source_anchor=anchor(cache,'CaptureStore.BumpWorldEpoch();')),dict(id='F02',status='OPEN_REQUIRES_ACTUAL_CASE_OR_PROOF',finding='Remaining coordinator/MarkRelit neighbor, distance and block-band arithmetic candidates need exact supported-domain proof or checked operations'),dict(id='F03',status='OPEN_REQUIRES_ACTUAL_CASE_OR_PROOF',finding='Actual ingress/refusal/owner pricing/lifecycle and current native dependency joins C03-C07 remain mandatory')])
    validate(result);negatives=[]
    for name in ('missing-row','missing-input','missing-consumer','missing-identity','foreign-source'):
        bad=copy.deepcopy(result)
        if name=='missing-row':bad['rows'].pop()
        elif name=='foreign-source':bad['rows'][0]['anchors'][0]['source']['sha256']='0'*64
        else:bad['rows'][0][{'missing-input':'producer_input','missing-consumer':'consumer','missing-identity':'identity_and_lifecycle'}[name]]=''
        try:validate(bad)
        except AssertionError:negatives.append(dict(mutation=name,rejected=True))
        else:raise AssertionError('unrejected source-map control '+name)
    assert source_snapshot(R)==snapshot
    result.update(negative_controls=negatives,refs=list(REFS.values()),C01_complete=False,M05_complete=False,N14_complete=False,full_S0_S6_complete=False)
    (B/'source-map.json').write_text(json.dumps(result,indent=2)+'\n',encoding='utf-8');print(result['status'],len(rows),'rows',len(numeric),'numeric candidates')


if __name__=='__main__':main()
