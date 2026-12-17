"""Join finite sea-profile oracle, retained tests, source scope and Release artifacts."""
import copy
from pathlib import Path
import runpy
import subprocess

ctx=runpy.run_path(str(Path(__file__).with_name('n14_m05_arithmetic_verify.py')))
previous=runpy.run_path(str(Path(__file__).with_name('n14_m05_sea_profile_verify.py')))
R=ctx['R']; B=ctx['B'].with_name('n14-m05-block-origin-r2')
ref,read,verify,linked,outcome=(ctx[k] for k in ('ref','read','verify','linked','outcome'))
def domains(text):
    previous['domains'](text)
    assert 'repair_block_origin_cases axis=13 xyz=2197 bands=13 traversal=12' in text

def main():
    summary=read(B/'summary.json');reg=linked(summary['registration']);contract=linked(reg['contract'])
    assert ctx['source_snapshot'](R)==reg['source']
    verify(reg['driver']);verify(reg['transform'])
    targets=contract['targets'];assert reg['targets']==targets and len(set(targets))==9
    unit=linked(summary['unit_build']);outcome(unit,1200)
    assert unit['command']==['cmake','--build','build/desktop-msvc','--config','Release','--target',*targets,'--parallel','8']
    assert [r['target'] for r in summary['rows']]==targets
    silent={'relight_install_planner_test':('RelightInstallPlannerTest.cpp',16),'mark_relit_characterization_test':('MarkRelitCharacterizationTest.cpp',27),'mark_relit_integration_test':('MarkRelitIntegrationTest.cpp',3)}
    def old(path):return subprocess.check_output(['git','show',contract['baseline_head']+':'+path],cwd=R).decode('utf-8').replace('\r\n','\n')
    for row in summary['rows']:
        verify(row['executable']);v=linked(row['outcome']);outcome(v,1200);assert v['command']==[row['executable']['path']]
        text=Path(v['stdout']['path']).read_text(encoding='utf-8')
        if row['target']=='terrain_mesh_dirty_seam_test':domains(text);domain_output=text
        if row['target'] in silent:
            name,count=silent[row['target']];path='src/Test/'+name;source=(R/path).read_text(encoding='utf-8');ref(R/path)
            assert source==old(path) and source.count('Expect(')-1==count
            assert '++failures;' in source and 'if (failures != 0)' in source and 'return EXIT_FAILURE;' in source and 'NDEBUG' not in source
            assert not text.strip() and not Path(v['stderr']['path']).read_text(encoding='utf-8').strip()
        else:assert text.strip()
    canonical=linked(summary['canonical_build']);outcome(canonical,2400)
    assert canonical['command'][1:]==['-B','tools/release_build_with_provenance.py']
    log=Path(canonical['stdout']['path']).read_text(encoding='utf-8-sig')
    assert 'ChunkEmergeCoordinator.cpp' in log and 'Release provenance:' in log and 'warning C4244' not in log and 'warning C4267' not in log
    record=linked(summary['provenance']);ctx['validate_record'](record,reg['source'],verify(summary['canonical_executable']));ctx['validate_record'](record,reg['source'],R/'bin/Cubatarium.exe')
    changed={'src/World/Core/MarkRelitInstall.cpp','src/World/Streaming/ChunkEmergeCoordinator.cpp','src/Render/Mesh/ChunkMeshCache.cpp','src/World/Mesh/WorldMeshService.cpp','src/World/Math/ChunkRepairEnvelope.h','src/Test/TerrainMeshDirtySeamTest.cpp'}
    actual=set(subprocess.check_output(['git','diff','--name-only',contract['baseline_head'],'HEAD','--','src','tools','shaders','cmake','CMakeLists.txt'],cwd=R,text=True).splitlines());assert actual==changed
    prior=read(B.with_name('n14-m05-sea-profile-r1')/'independent-verification.json');reconstructed=[]
    for item in prior['refs']:
        path=Path(item['path']);relative=path.relative_to(R).as_posix() if path.is_relative_to(R) else ''
        if relative in changed:
            raw=old(relative).encode('utf-8');matches=[x for x in (raw,raw.replace(b'\n',b'\r\n')) if ctx['hashlib'].sha256(x).hexdigest()==item['sha256'] and len(x)==item['bytes']];assert matches
            archive=B/'prior-source'/relative;archive.parent.mkdir(parents=True,exist_ok=True);assert not archive.exists();archive.write_bytes(matches[0]);reconstructed.append(dict(prior_reference=item,archive=ref(archive),commit=contract['baseline_head']))
        else:verify(item)
    for path in changed:ref(R/path)
    test=(R/'src/Test/TerrainMeshDirtySeamTest.cpp').read_text(encoding='utf-8');base=old('src/Test/TerrainMeshDirtySeamTest.cpp')
    start=test.index('void CheckRepairBlockOriginsAndTraversal()');end=test.index('int main()')
    assert test[:start].rstrip()==base[:base.index('int main()')].rstrip()
    assert test[end:].replace('  CheckRepairBlockOriginsAndTraversal();\n','')==base[base.index('int main()'):]
    for code in ('int64_t first=int64_t(axis)*16','first>=low && first+15<=high','int64_t(interval.second)-interval.first+1','int64_t index=0;index<count;++index','actual.size()<=5'):
        assert code in test,code
    helper_path='src/World/Math/ChunkRepairEnvelope.h';helper=(R/helper_path).read_text(encoding='utf-8');old_helper=old(helper_path)
    assert helper[helper.index('inline int64_t ChunkRepairAxisDistance'):]==old_helper[old_helper.index('inline int64_t ChunkRepairAxisDistance'):]
    assert '#include "World/Chunks/ChunkDimensions.h"' in helper
    for code in ('int64_t(chunk_axis) * CHUNK_SIZE','first + CHUNK_SIZE - 1','first < std::numeric_limits<int>::min()','last > std::numeric_limits<int>::max()','if (!x || !y || !z)','for (int64_t cy = first; cy <= int64_t(last); ++cy)'):
        assert code in helper,code
    cache_path='src/Render/Mesh/ChunkMeshCache.cpp';cache=(R/cache_path).read_text(encoding='utf-8');expected=old(cache_path)
    a=expected.index('void UChunkMeshCache::RemoveColumn(');b=expected.index('size_t UChunkMeshCache::GetGreedyVertexCount()',a)
    block=expected[a:b].replace('for (int cy = min_cy; cy <= max_cy; ++cy)','ForEachChunkRepairSlice(min_cy, max_cy, [&](int cy)').replace('    }\n  }\n  if (CpuFluidSurfaceBuild.Ground()', '    }\n  });\n  if (CpuFluidSurfaceBuild.Ground()')
    assert cache==expected[:a]+block+expected[b:]
    service_path='src/World/Mesh/WorldMeshService.cpp';service=(R/service_path).read_text(encoding='utf-8');expected=old(service_path)
    a=expected.index('int UWorldMeshService::MarkMissingSlicesDirtyPriority(');b=expected.index('{\n',a)+2
    assert service==expected[:b]+'  if (min_y > max_y)\n    return 0;\n'+expected[b:]
    relit=(R/'src/World/Core/MarkRelitInstall.cpp').read_text(encoding='utf-8')
    preflight=relit.index('if (!representable(ground)');first_owner=relit.index('ColumnRecord &col_rec =')
    assert preflight<first_owner and 'plan.mark_dirty_priority.end(), representable)' in relit and 'plan.mark_dirty.end(), representable)' in relit
    batch=relit.index('if (!std::all_of(relit_chunks.begin()');assert batch<relit.index('NoteChunkSliceLightCalculationSettled(coord);')
    assert 'continue; // Do not create a band or finalize an unsupported slice.' in relit
    assert relit.index('const auto block_origin = RepairChunkBlockOrigin(coord);',batch)<relit.index('YBand &band = bands[col];')
    assert 'column_origin->x, column_origin->z, /*priority=*/true,' in relit
    for forbidden in ('coord.x * CHUNK_SIZE','coord.z * CHUNK_SIZE','coord.y * CHUNK_SIZE','(coord.y + 1) * CHUNK_SIZE','key.x * CHUNK_SIZE','key.y * CHUNK_SIZE'):assert forbidden not in relit
    coordinator=(R/'src/World/Streaming/ChunkEmergeCoordinator.cpp').read_text(encoding='utf-8')
    a=coordinator.index('const auto peer_block_origin =');assert a<coordinator.index('SeaSeamRemeshCoalesceCols.insert(peer)',a)<coordinator.index('TryConsumeDirtyAdmit()',a)<coordinator.index('TryBeginBoundaryOverlayRepair(',a)
    assert 'const int ymin = peer_block_origin->y;' in coordinator
    for name in ('owned','coord','hole'):
        assert name+'.y * CHUNK_SIZE' not in coordinator
        assert name+'_block_origin->y + CHUNK_SIZE - 1' in coordinator
    a=coordinator.index('const auto owned_block_origin =');assert a<coordinator.index('SoftDeferUnderfeetMarkEpoch[owned] = epoch;',a)
    a=coordinator.index('const auto coord_block_origin =');assert a<coordinator.index('ColumnWorkKind::PromoteRelight',a)<coordinator.index('++immediate;',a)
    a=coordinator.index('const auto hole_block_origin = RepairChunkBlockOrigin(hole);');assert 'return false;' in coordinator[a:][:160]
    assert a<coordinator.index('s_last_carve_hole = hole;',a)
    a=coordinator.index('if (!TrySeaSeamRemeshYRangeForPublisher(');assert 'remesh_min_y > remesh_max_y)' in coordinator[a:][:320] and a<coordinator.index('SeaSeamRemeshCoalesceCols.insert(n)',a)
    # The exact reviewed source diff is retained as a frozen artifact alongside
    # the explicit producer/admission and byte-identical removal-body checks.
    patch=subprocess.check_output(['git','diff',contract['baseline_head'],'HEAD','--','src'],cwd=R)
    patch_path=B/'reviewed-source.diff';assert not patch_path.exists();patch_path.write_bytes(patch);ref(patch_path)
    verify(ref(R/'docs/streaming/readers/n14_m05_block_origin_retry_run.py'))
    failed=B.with_name('n14-m05-block-origin-r1')/'unit-build/outcome.json';failure=read(failed)
    assert failure['exit_code']!=0 and not failure['timeout'];verify(failure['stdout']);verify(failure['stderr'])
    assert "'CHUNK_SIZE': undeclared identifier" in Path(failure['stdout']['path']).read_text(encoding='utf-8-sig')
    negatives=[]
    for name in ('missing-origin-domain','wrong-origin-count','missing-old-domain','timeout'):
        try:
            if name=='timeout':bad=copy.deepcopy(unit);bad['timeout']=True;outcome(bad,1200)
            else:
                bad=domain_output.replace('repair_block_origin_cases axis=13 xyz=2197 bands=13 traversal=12','' if name=='missing-origin-domain' else 'repair_block_origin_cases axis=13 xyz=2196 bands=13 traversal=12') if name!='missing-old-domain' else domain_output.replace('repair_face_coordinate_cases=4374','')
                domains(bad)
        except AssertionError:negatives.append(dict(mutation=name,rejected=True))
        else:raise AssertionError('unrejected control '+name)
    assert ctx['source_snapshot'](R)==reg['source']
    result=dict(status='PASS_SCOPED_M05_BLOCK_ORIGIN_REMOVAL_AND_RELEASE9',contract=reg['contract'],reader=ref(__file__),summary=ref(B/'summary.json'),source_sha256=reg['source']['sha256'],axis_origin_cases=13,chunk_origin_cases=2197,slice_band_cases=13,inclusive_intervals=12,current_Release_routes=9,canonical_Release_compilation=True,negative_controls=negatives,prior_source_reference_reconstructions=reconstructed,refs=list(ctx['REFS'].values()),C02_complete=False,M05_complete=False,N14_complete=False,full_S0_S6_complete=False,next_action='Combine C02 source/domain closure and qualify remaining source-bounded traversal sites;C03-C08 remain open.')
    path=B/'independent-verification.json';assert not path.exists();path.write_text(ctx['json'].dumps(result,indent=2)+'\n',encoding='utf-8');print(result['status'])
if __name__=='__main__':main()
