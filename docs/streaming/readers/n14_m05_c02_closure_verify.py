"""Finite original C02 seven-family source/numeric join; no whole audit or new run."""
import copy
import json
from pathlib import Path
import runpy
import subprocess
import traceback

ctx=runpy.run_path(str(Path(__file__).with_name('n14_m05_arithmetic_verify.py')))
domain_reader=runpy.run_path(str(Path(__file__).with_name('n14_m05_consumer_join_verify.py')))
R=ctx['R'];D=R/'docs/streaming';B=ctx['B'].with_name('n14-m05-c02-closure-r2')
ref,read,verify,linked,outcome=(ctx[k] for k in ('ref','read','verify','linked','outcome'))
def source(path):
    p=R/path;ref(p);return p.read_text(encoding='utf-8')
def require(text,*fragments):
    for fragment in fragments:assert fragment in text,fragment

def validate(value,text):
    assert [r['id'] for r in value['rows']]==[f'R{i:02}' for i in range(1,8)]
    assert not value['remaining_gaps'] and not value['lifecycle_acceptance']
    assert not value['producer_cardinality_bound'] and not value['whole_runtime_qualified']
    for row in value['rows']:
        assert row['verdict']=='PASS_NUMERIC_SOURCE' and row['proofs'] and row['gate']
        verify(row['source'])
    domain_reader['domains'](text)

def main():
    B.mkdir(exist_ok=False)
    contract_path=D/'S4_02_M05_C02_COMBINED_CLOSURE_R2_CONTRACT_2026_12_11.json';contract=read(contract_path)
    original=linked(contract['original_contract']);assert original['original_C02_gate']==contract['original_C02_gate']
    snapshot=ctx['source_snapshot'](R);assert snapshot['sha256']==contract['source_sha256']
    assert not subprocess.check_output(['git','diff','--name-only',contract['baseline_head'],'HEAD','--','src','tools','shaders','cmake','CMakeLists.txt'],cwd=R,text=True).strip()
    frozen=linked(contract['latest_frozen_verification']);assert frozen['source_sha256']==snapshot['sha256'] and frozen['current_Release_routes']==10
    for item in frozen['refs']:verify(item)
    summary=linked(frozen['summary']);reg=linked(summary['registration']);assert reg['source']==snapshot
    unit=linked(summary['unit_build']);outcome(unit,1200)
    targets=reg['targets'];assert len(set(targets))==10 and targets[-1]=='miss_first_mesh_class_test'
    assert unit['command']==['cmake','--build','build/desktop-msvc','--config','Release','--target',*targets,'--parallel','8']
    assert [x['target'] for x in summary['rows']]==targets
    for row in summary['rows']:
        verify(row['executable']);v=linked(row['outcome']);outcome(v,1200);assert v['command']==[row['executable']['path']]
        if row['target']=='terrain_mesh_dirty_seam_test':domain_output=Path(v['stdout']['path']).read_text(encoding='utf-8');domain_reader['domains'](domain_output)
    canonical=linked(summary['canonical_build']);outcome(canonical,2400)
    assert canonical['command'][1:]==['-B','tools/release_build_with_provenance.py']
    record=linked(summary['provenance']);ctx['validate_record'](record,snapshot,verify(summary['canonical_executable']));ctx['validate_record'](record,snapshot,R/'bin/Cubatarium.exe')
    components=[]
    for item in contract['component_receipts']:
        receipt=linked(item);v=linked(receipt['verification']);w=read(Path(receipt['required_committed_witness']))
        assert receipt['status'].startswith('PASS') and v['status'].startswith('PASS') and w['status'].startswith('PASS')
        assert w['receipt']==item and w['verification']==receipt['verification']
        assert not receipt.get('M05_complete',False) and not receipt.get('N14_complete',False)
        components.append(dict(receipt=item,verification=receipt['verification'],committed_witness=ref(Path(receipt['required_committed_witness']))))
    assert len(components)==13
    old_map=linked(original['source_map']);assert [r['id'] for r in old_map['rows']]==[f'R{i:02}' for i in range(1,8)]
    helper=source('src/World/Math/ChunkRepairEnvelope.h');sea=source('src/World/Streaming/SeaSeamRemeshPolicy.h')
    relit=source('src/World/Core/MarkRelitInstall.cpp');cache=source('src/Render/Mesh/ChunkMeshCache.cpp');service=source('src/World/Mesh/WorldMeshService.cpp');coord=source('src/World/Streaming/ChunkEmergeCoordinator.cpp');demand=source('src/World/Streaming/ChunkRenderDemand.cpp')
    profile=source('src/World/Math/WorldVerticalProfile.h');protocol=source('src/World/Streaming/ColumnRecordProducerProtocol.h');dh=source('src/World/Streaming/ChunkRenderDemand.h')
    # R01: the whole input,not only the surviving valid band,is checked before
    # settlement. The plan guard is before its first accepted record mutation.
    a=relit.index('if (!std::all_of(relit_chunks.begin()');assert a<relit.index('NoteChunkSliceLightCalculationSettled(coord);')
    assert relit.index('if (!representable(ground)')<relit.index('ColumnRecord &col_rec =')
    require(relit,'column_origin->x, column_origin->z, /*priority=*/true,','const int chunk_base_y = block_origin->y;','RepairBlockBandLower(','RepairBlockBandUpper(','const int64_t focus_horiz')
    for bad in ('coord.x * CHUNK_SIZE','coord.y * CHUNK_SIZE','coord.z * CHUNK_SIZE','key.x * CHUNK_SIZE','key.y * CHUNK_SIZE'):assert bad not in relit
    require(protocol,'void AddFocusDistance(int64_t distance)','Add(0x4453543634ull)','out.AddFocusDistance(p.focus_horiz)','if(n>UINT64_MAX-items)known=false')
    # R02: all mapped halo transforms are checked. Actual downstream dirty
    # consumers are joined;the additional policy no longer narrows distance.
    require(cache,'MeshRepairNeighborOffset(dependent_coord, changed_coord)','OffsetChunkForRepair(changed_coord, {dx,dy,dz})','OffsetChunkForRepair(chunk_coord, offset)','return PublishedLightHaloState::Unavailable;')
    a=cache.index('void UChunkMeshCache::DrainMeshDependencyInvalidations(');b=cache.index('void UChunkMeshCache::RequestPackedSettingsRetirement()',a);drains=cache[a:b]
    assert drains.count('RepairDependencyOrderKey(')==2 and drains.count('const int64_t horiz = ChunkRepairHorizontalDistance(')==3
    require(drains,'RepairDependencyEnqueueBudget(max_schedule_per_frame)','MarkDirtyPriority(coord, reason);','PendingMeshDependencyInvalidations_.erase(coord);','MarkDirty(coord, MeshRevisionBumpReason::PriorityRelitInstallRepair);')
    assert 'std::abs(coord.' not in drains
    a=cache.index('void UChunkMeshCache::MarkDirty(glm::ivec3 chunkCoord,');b=cache.index('bool UChunkMeshCache::PrioritizeVisibleLightRepairRemesh(',a);dirty=cache[a:b]
    assert dirty.count('ChunkRepairHorizontalDistance(')==6 and 'std::abs(chunkCoord.' not in dirty
    require(dirty,'RepairSliceInPreferredBand(chunkCoord.y, pref_cy)','int64_t miss_horiz = 999;')
    require(source('src/World/Mesh/Contracts/MeshApplyPolicy.h'),'bool hole_drain_mode, int64_t horiz, bool fm_starvation')
    # R03: empty intervals do not reach shared visitors,which use wide slice
    # iteration and representable-neighbor intersection for normal/priority.
    assert service.count('ForEachSeamedRepairSlice(')==2
    require(service,'if (min_y > max_y)','Cache.InvalidateFluidSurfaceForColumn(')
    require(helper,'if(min_y>max_y)return;','for(int64_t cy=first;cy<=last;++cy)','OffsetChunkForRepair({center.x,0,center.z},{dx,0,dz})')
    require(cache,'ForEachHorizontalRepairColumn(ground_chunk_coord, include_neighbors,')
    # R04: these loop/guard domains precede all array indexing and bit shifts.
    require(coord,'RepairQueueAttemptCount(PendingFaceDebtRepairs_.size(), budget)','face < 6','OffsetChunkForRepair(coord, ChunkMeshFaceNeighborDelta(face))','OffsetChunkForRepair(peer, ChunkMeshFaceNeighborDelta(neighbor_face))','GetVerticalProfile().SliceBounds(')
    require(profile,'chunk_size <= 0','static_cast<int64_t>(cy) * chunk_size','const int64_t high = low + chunk_size - 1;','if (high < MinY || low > MaxY)')
    # R05: signed-focus loops are bounded by the checked exact ingress. The
    # camera/sea/surface/profile cy inputs are integer-block-derived.
    require(coord,'world.GetEffectiveRenderDistance(), focus_ground);','if (!repair_focus)','const int focus_radius = repair_focus->radius;','const int diam = repair_focus->diameter;','const int cells = repair_focus->cells;','cur_focus_ring.reserve(repair_focus->prefetch_columns);','RepairChunkAxisFromPosition(eye.y)','preferred_cy = FloorDiv(column.surfaceBlockY, CHUNK_SIZE);','const int sea_cy = FloorDiv(procedural.SeaLevel, CHUNK_SIZE);','for (int cy = sea_cy - 4; cy <= sea_cy + 2','const int scan_r = std::min(focus_radius, 4);','const int scan_r = std::max(4, focus_radius);')
    assert coord.index('if (!repair_focus)')<coord.index('mesh_service.SetMeshRebuildFocus(')
    require(helper,'diameter > std::numeric_limits<int>::max() / diameter','std::max<int64_t>(4, radius)','int64_t(axis) - extent < std::numeric_limits<int>::min()','int64_t(axis) + extent > std::numeric_limits<int>::max()')
    require(coord,'const auto peer_block_origin = RepairChunkBlockOrigin(peer);','const auto owned_block_origin = RepairChunkBlockOrigin(owned);','const auto coord_block_origin = RepairChunkBlockOrigin(coord);','if (!TrySeaSeamRemeshYRangeForPublisher(')
    assert coord.count('SeaSeamRemeshCoalesceCols.insert(')==3
    require(sea,'ChunkRepairAxisDistance(chunk_cy, sea_cy)','if (chunk_size <= 0 || min_height > max_height)','int64_t(publisher_cy) * chunk_size','if (min_y > max_y)','return -1; // Unsupported profile')
    require(source('src/World/Streaming/ChunkEmergeCoordinator.h'),'std::unordered_set<glm::ivec3, IVec3Hash> SeaSeamRemeshCoalesceCols;')
    require(source('src/World/Streaming/EnterVisualWarmupPolicy.h'),'return std::min(max_cy, preferred_cy + 2);')
    require(source('src/World/Core/FluidColumnSurfaceQuery.h'),'int surfaceBlockY{0};')
    require(source('src/WorldGen/Core/ProceduralSettings.h'),'int SeaLevel{','int MinHeight{','int MaxHeight{')
    require(source('src/World/Chunks/ChunkManager.cpp'),'glm::ivec3 UChunkManager::WorldToChunk(glm::ivec3 worldPos)','FloorDiv(worldPos.x, CHUNK_SIZE)','FloorDiv(worldPos.y, CHUNK_SIZE)')
    require(source('src/World/Chunks/ChunkDimensions.h'),'constexpr int CHUNK_SIZE = 16;')
    require(source('src/World/Math/GridMath.cpp'),'(static_cast<int64_t>(a) - b + 1) / b')
    # R06: numeric identity is exact XYZ plus un-narrowed typed operands;
    # actual old/new lifecycle and physical owners remain C04/C05/C06.
    require(dh,'glm::ivec3 coord{};','uint64_t world_epoch{0};','uint64_t incarnation{0};','uint64_t overlay_repair_peer_incarnation[6]{};','uint64_t overlay_repair_peer_coverage_gen[6]{};','uint64_t overlay_repair_target_light_rev[6]{};')
    require(demand,'if (face < 0 || face >= 6)','rec->overlay_repair_peer_incarnation[face] == peer_incarnation','rec->overlay_repair_peer_coverage_gen[face] == peer_coverage_gen','rec->overlay_repair_target_light_rev[face] == target_light_rev','if (waiting == 0 && peer_gen == 0)','if (waiting != 0 && peer_gen == 0)','if (!has_identity || rec.world_epoch != world_epoch ||')
    # R07: final-source reconstruction already proved removal body unchanged;
    # direct interface and real unload inputs are pinned again here.
    require(cache,'ForEachChunkRepairSlice(min_cy, max_cy, [&](int cy)','PendingStaleLightRemeshes_.erase(slice);','PendingMeshDependencyInvalidations_.erase(slice);')
    require(helper,'for (int64_t cy = first; cy <= int64_t(last); ++cy)')
    require(service,'Cache.RemoveColumn(ground_coord, min_cy, max_cy);')
    streaming=source('src/World/Streaming/WorldStreaming.cpp')
    require(streaming,'FloorDiv(world.GetProceduralSettings().MinHeight, CHUNK_SIZE)','world.GetMeshService().RemoveColumn(ground, min_cy, highest_cy);')
    # Interval proofs,not sampled runtime peaks: monotonic floor division of
    # the complete int32 block domain gives every supported cy. Its +/-4
    # expansions still fit int32; full int32 removal increments fit int64.
    low=-(1<<31);high=(1<<31)-1;cy_low=low//16;cy_high=high//16
    assert (cy_low,cy_high)==(-134217728,134217727)
    assert low<=cy_low-4<=cy_high+4<=high
    max_width=__import__('math').isqrt(high);radius=(max_width-1)//2;diameter=radius*2+1
    assert radius==23169 and diameter*diameter<=high<(diameter+2)*(diameter+2)
    assert 2*radius*radius<=high and (radius+1)*(radius+1)<=high
    assert low<=cy_low-radius and cy_high+radius<=high
    assert high+1<(1<<63)-1 and abs(low)*high+high<(1<<63)-1
    math_proofs=dict(int32_domain=[low,high],block_derived_cy=[cy_low,cy_high],largest_default_cy_expansion=[cy_low-4,cy_high+4],index_capacity_maximum_radius=radius,largest_linear_cells=diameter*diameter,largest_squared_view_offset=2*radius*radius,prefetch_columns=(radius+1)*(radius+1),halo_indices=list(range(26)),face_indices=list(range(6)),full_int32_remove_successor=high+1,method='Monotone interval bounds and exact checked source formulas;no cardinality/RAM/runtime-lifecycle claim')
    proofs={
      'R01':['Whole batch/plan checked before settle/record mutation','Checked XYZ and slice-end arithmetic','Wide distance producer encoding retains extension domain'],
      'R02':['All26 checked neighbor/inverse halo offsets','Both sort keys,3 activation gates and budget arithmetic','All6 actual dirty consumer distances and connected int64 policy'],
      'R03':['Real normal/priority/fluid visitors and empty rejection','Full block-derived cy interval fits shared wide iteration'],
      'R04':['Face indices0..5,halo0..25 and checked coordinates','Queue count clamps before narrowing','Wide clipped SliceBounds or explicit missing intersection'],
      'R05':['Exact checked requested radius,no clamp;corner and signed index bounds','Residual focus additions,view-square and reserve interval proof','Camera/sea/profile/surface-derived cy +/- constants bounded','All3 actual exact-key ingress and checked bands before admission'],
      'R06':['Exact signed XYZ owner and typed64bit identity/repair operands','Face guard before array/shift','Unknown generation0 cannot satisfy debt;source encoding retains wide domain'],
      'R07':['Actual unchanged removal body wired to int64 inclusive traversal','Full int endpoint successor representable;reversed intervals empty','Real unload profile bounds/interface pinned']}
    rows=[dict(id=row['id'],source=ref(R/row['source']),gate=row['gate'],proofs=proofs[row['id']],verdict='PASS_NUMERIC_SOURCE') for row in original['rows']]
    value=dict(rows=rows,remaining_gaps=[],lifecycle_acceptance=False,producer_cardinality_bound=False,whole_runtime_qualified=False)
    validate(value,domain_output);controls=[]
    for name in ('missing-family','unresolved-gap','foreign-source','missing-retained-domain','false-lifecycle'):
        bad=copy.deepcopy(value);text=domain_output
        if name=='missing-family':bad['rows'].pop()
        elif name=='unresolved-gap':bad['remaining_gaps']=['UNQUALIFIED']
        elif name=='foreign-source':bad['rows'][0]['source']['sha256']='0'*64
        elif name=='missing-retained-domain':text=text.replace('repair_distance_source_protocol_cases=11','')
        else:bad['lifecycle_acceptance']=True
        try:validate(bad,text)
        except AssertionError:controls.append(dict(mutation=name,rejected=True))
        else:raise AssertionError('unrejected closure control '+name)
    assert ctx['source_snapshot'](R)==snapshot
    result=dict(status='PASS_M05_C02_NUMERIC_SOURCE_CLOSURE_REQUIRES_COMMITTED_ACCEPTANCE',contract=ref(contract_path),reader=ref(__file__),source_sha256=snapshot['sha256'],latest_frozen_verification=contract['latest_frozen_verification'],components=components,mathematical_proofs=math_proofs,current_Release_routes=10,new_builds=0,new_tests=0,negative_controls=controls,**value,refs=list(ctx['REFS'].values()),C02_pass_candidate=True,C02_complete=False,M05_complete=False,N14_complete=False,full_S0_S6_complete=False)
    (B/'independent-verification.json').write_text(json.dumps(result,indent=2)+'\n',encoding='utf-8');print(result['status'])

if __name__=='__main__':
    try:main()
    except Exception:
        if B.exists():
            (B/'failed-reader.py').write_bytes(Path(__file__).read_bytes())
            (B/'failure.txt').write_text(traceback.format_exc(),encoding='utf-8')
        raise
