"""Join finite sea-profile oracle, retained tests, source scope and Release artifacts."""
import copy
from pathlib import Path
import runpy
import subprocess

ctx=runpy.run_path(str(Path(__file__).with_name('n14_m05_arithmetic_verify.py')))
previous=runpy.run_path(str(Path(__file__).with_name('n14_m05_dependency_order_verify.py')))
R=ctx['R']; B=ctx['B'].with_name('n14-m05-focus-envelope-r1')
ref,read,verify,linked,outcome=(ctx[k] for k in ('ref','read','verify','linked','outcome'))
def domains(text):
    previous['domains'](text)
    assert 'repair_focus_envelope cases=5746' in text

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
    prior=read(B.with_name('n14-m05-dependency-order-r1')/'independent-verification.json');reconstructed=[]
    for item in prior['refs']:
        path=Path(item['path']);relative=path.relative_to(R).as_posix() if path.is_relative_to(R) else ''
        if relative in changed:
            raw=old(relative).encode('utf-8');matches=[x for x in (raw,raw.replace(b'\n',b'\r\n')) if ctx['hashlib'].sha256(x).hexdigest()==item['sha256'] and len(x)==item['bytes']];assert matches
            archive=B/'prior-source'/relative;archive.parent.mkdir(parents=True,exist_ok=True);assert not archive.exists();archive.write_bytes(matches[0]);reconstructed.append(dict(prior_reference=item,archive=ref(archive),commit=contract['baseline_head']))
        else:verify(item)
    for path in changed:ref(R/path)
    test=(R/'src/Test/TerrainMeshDirtySeamTest.cpp').read_text(encoding='utf-8');base=old('src/Test/TerrainMeshDirtySeamTest.cpp')
    start=test.index('void CheckRepairFocusEnvelope()');end=test.index('int main()')
    assert test[:start].rstrip()==base[:base.index('int main()')].rstrip()
    assert test[end:].replace('  CheckRepairFocusEnvelope();\n','')==base[base.index('int main()'):]
    for code in ('std::floor(std::sqrt(double(high)))','uint32_t(axis)^uint32_t(0x80000000u)','uint64_t(0xffffffffu)-index>=extent','uint64_t(actual->radius)==radius'):
        assert code in test,code
    path='src/World/Math/ChunkRepairEnvelope.h';helper=(R/path).read_text(encoding='utf-8');old_helper=old(path)
    a=helper.index('struct RepairFocusEnvelope');b=helper.index('inline int RepairQueueAttemptCount',a)
    assert helper[:a]+helper[b:]==old_helper
    for code in ('std::max<int64_t>(1, effective_render_distance) + 1','diameter > std::numeric_limits<int>::max() / diameter','std::max<int64_t>(4, radius)','int64_t(axis) - extent < std::numeric_limits<int>::min()','int64_t(axis) + extent > std::numeric_limits<int>::max()','static_cast<int>(diameter * diameter)','static_cast<size_t>((radius + 1) * (radius + 1))'):
        assert code in helper,code
    assert helper.index('diameter > std::numeric_limits<int>::max() / diameter')<helper.index('static_cast<int>(diameter * diameter)')
    assert 'clamp' not in helper[a:b].replace('never clamped','')
    path='src/World/Streaming/ChunkEmergeCoordinator.cpp';actual=(R/path).read_text(encoding='utf-8');expected=old(path)
    replacements=[('  const int focus_radius = world.GetStreamingFocusRadius();','  const auto repair_focus = TryRepairFocusEnvelope(\n      world.GetEffectiveRenderDistance(), focus_ground);\n  if (!repair_focus)\n    return; // Unsupported numeric envelope retains pending repair owners.\n  const int focus_radius = repair_focus->radius;',1),('    const int diam = 2 * heal_r + 1;\n    const int cells = std::max(1, diam * diam);','    const int diam = repair_focus->diameter;\n    const int cells = repair_focus->cells;',1),('    cur_focus_ring.reserve(\n        static_cast<size_t>((focus_radius + 1) * (focus_radius + 1)));','    cur_focus_ring.reserve(repair_focus->prefetch_columns);',1)]
    for before,after,count in replacements:assert expected.count(before)==count;expected=expected.replace(before,after)
    assert actual==expected
    assert actual.index('if (!repair_focus)')<actual.index('mesh_service.SetMeshRebuildFocus(')<actual.index('SeaSeamRemeshCoalesceCols.insert(peer)')
    patch_path=B/'reviewed-source.diff';assert not patch_path.exists();patch_path.write_bytes(subprocess.check_output(['git','diff',contract['baseline_head'],'HEAD','--','src'],cwd=R));ref(patch_path)
    negatives=[]
    for name in ('missing-focus-domain','wrong-focus-count','missing-old-domain','timeout'):
        try:
            if name=='timeout':bad=copy.deepcopy(unit);bad['timeout']=True;outcome(bad,1200)
            else:
                bad=domain_output.replace('repair_focus_envelope cases=5746','' if name=='missing-focus-domain' else 'repair_focus_envelope cases=5745') if name!='missing-old-domain' else domain_output.replace('repair_face_coordinate_cases=4374','')
                domains(bad)
        except AssertionError:negatives.append(dict(mutation=name,rejected=True))
        else:raise AssertionError('unrejected control '+name)
    assert ctx['source_snapshot'](R)==reg['source']
    result=dict(status='PASS_SCOPED_M05_NG02_FOCUS_ENVELOPE_AND_RELEASE9',contract=reg['contract'],reader=ref(__file__),summary=ref(B/'summary.json'),source_sha256=reg['source']['sha256'],envelope_cases=5746,NG02_complete=True,current_Release_routes=9,canonical_Release_compilation=True,negative_controls=negatives,prior_source_reference_reconstructions=reconstructed,refs=list(ctx['REFS'].values()),C02_complete=False,M05_complete=False,N14_complete=False,full_S0_S6_complete=False,next_action='NG03 combined original R01-R07 C02 numeric and source-identity closure;C03-C08 remain open.')
    path=B/'independent-verification.json';assert not path.exists();path.write_text(ctx['json'].dumps(result,indent=2)+'\n',encoding='utf-8');print(result['status'])
if __name__=='__main__':main()
