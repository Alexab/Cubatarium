"""Join finite sea-profile oracle, retained tests, source scope and Release artifacts."""
import copy
from pathlib import Path
import runpy
import subprocess

ctx=runpy.run_path(str(Path(__file__).with_name('n14_m05_arithmetic_verify.py')))
previous=runpy.run_path(str(Path(__file__).with_name('n14_m05_block_origin_verify.py')))
R=ctx['R']; B=ctx['B'].with_name('n14-m05-numeric-ingress-r1')
ref,read,verify,linked,outcome=(ctx[k] for k in ('ref','read','verify','linked','outcome'))
def domains(text):
    previous['domains'](text)
    assert 'repair_numeric_ingress queue=78 camera=12' in text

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
    changed={'src/World/Streaming/ChunkEmergeCoordinator.cpp','src/World/Math/ChunkRepairEnvelope.h','src/Test/TerrainMeshDirtySeamTest.cpp'}
    actual=set(subprocess.check_output(['git','diff','--name-only',contract['baseline_head'],'HEAD','--','src','tools','shaders','cmake','CMakeLists.txt'],cwd=R,text=True).splitlines());assert actual==changed
    prior=read(B.with_name('n14-m05-block-origin-r2')/'independent-verification.json');reconstructed=[]
    for item in prior['refs']:
        path=Path(item['path']);relative=path.relative_to(R).as_posix() if path.is_relative_to(R) else ''
        if relative in changed:
            raw=old(relative).encode('utf-8');matches=[x for x in (raw,raw.replace(b'\n',b'\r\n')) if ctx['hashlib'].sha256(x).hexdigest()==item['sha256'] and len(x)==item['bytes']];assert matches
            archive=B/'prior-source'/relative;archive.parent.mkdir(parents=True,exist_ok=True);assert not archive.exists();archive.write_bytes(matches[0]);reconstructed.append(dict(prior_reference=item,archive=ref(archive),commit=contract['baseline_head']))
        else:verify(item)
    for path in changed:ref(R/path)
    test=(R/'src/Test/TerrainMeshDirtySeamTest.cpp').read_text(encoding='utf-8');base=old('src/Test/TerrainMeshDirtySeamTest.cpp')
    start=test.index('void CheckRepairNumericIngress()');end=test.index('int main()')
    assert test[:start].rstrip()==base[:base.index('int main()')].rstrip()
    assert test[end:].replace('  CheckRepairNumericIngress();\n','')==base[base.index('int main()'):]
    for code in ('queued<uint64_t(budget)?uint64_t(queued):uint64_t(budget)','std::nextafter(high,0.0f)','block/16-(block%16<0?1:0)'):
        assert code in test,code
    path='src/World/Math/ChunkRepairEnvelope.h';helper=(R/path).read_text(encoding='utf-8');old_helper=old(path)
    assert helper[helper.index('// The whole fixed-size chunk'):]==old_helper[old_helper.index('// The whole fixed-size chunk'):]
    assert 'static_cast<int>(std::min(queued, static_cast<size_t>(budget)))' in helper
    assert 'if (budget <= 0)' in helper
    assert 'std::floor(static_cast<double>(position))' in helper
    assert '!std::isfinite(block) || block < std::numeric_limits<int>::min()' in helper
    assert 'block > std::numeric_limits<int>::max()' in helper
    path='src/World/Streaming/ChunkEmergeCoordinator.cpp';actual=(R/path).read_text(encoding='utf-8');expected=old(path)
    replacements=[('const int attempts = std::min<int>(budget, PendingFaceDebtRepairs_.size());','const int attempts = RepairQueueAttemptCount(PendingFaceDebtRepairs_.size(), budget);',1),('    preferred_cy = FloorDiv(static_cast<int>(std::floor(eye.y)), CHUNK_SIZE);','    if (const auto camera_cy = RepairChunkAxisFromPosition(eye.y))\n      preferred_cy = *camera_cy; // Otherwise retain the integer block focus.',1),('                  const glm::ivec3 neighbor(hole.x + dx, hole.y, hole.z + dz);','                  const auto checked_hole_neighbor = OffsetChunkForRepair(hole, {dx,0,dz});\n                  if (!checked_hole_neighbor)\n                    continue;\n                  const glm::ivec3 neighbor = *checked_hole_neighbor;',2)]
    for before,after,count in replacements:
        assert expected.count(before)==count;expected=expected.replace(before,after)
    assert actual==expected
    assert actual.index('int preferred_cy = focus_ground.y;')<actual.index('RepairChunkAxisFromPosition(eye.y)')
    # The source preimages and unchanged remainder establish that rejection
    # precedes dirty admission and enqueue, with no manufactured completion.
    patch_path=B/'reviewed-source.diff';assert not patch_path.exists();patch_path.write_bytes(subprocess.check_output(['git','diff',contract['baseline_head'],'HEAD','--','src'],cwd=R));ref(patch_path)
    negatives=[]
    for name in ('missing-ingress-domain','wrong-ingress-count','missing-old-domain','timeout'):
        try:
            if name=='timeout':bad=copy.deepcopy(unit);bad['timeout']=True;outcome(bad,1200)
            else:
                bad=domain_output.replace('repair_numeric_ingress queue=78 camera=12','' if name=='missing-ingress-domain' else 'repair_numeric_ingress queue=77 camera=12') if name!='missing-old-domain' else domain_output.replace('repair_face_coordinate_cases=4374','')
                domains(bad)
        except AssertionError:negatives.append(dict(mutation=name,rejected=True))
        else:raise AssertionError('unrejected control '+name)
    assert ctx['source_snapshot'](R)==reg['source']
    result=dict(status='PASS_SCOPED_M05_NUMERIC_INGRESS_AND_RELEASE9',contract=reg['contract'],reader=ref(__file__),summary=ref(B/'summary.json'),source_sha256=reg['source']['sha256'],queue_cases=78,camera_cases=12,checked_hole_neighbor_sites=2,current_Release_routes=9,canonical_Release_compilation=True,negative_controls=negatives,prior_source_reference_reconstructions=reconstructed,refs=list(ctx['REFS'].values()),C02_complete=False,M05_complete=False,N14_complete=False,full_S0_S6_complete=False,next_action='Resolve pinned R02 ordering/budget and R05 radius envelope gaps,then combined C02 proof;C03-C08 remain open.')
    path=B/'independent-verification.json';assert not path.exists();path.write_text(ctx['json'].dumps(result,indent=2)+'\n',encoding='utf-8');print(result['status'])
if __name__=='__main__':main()
