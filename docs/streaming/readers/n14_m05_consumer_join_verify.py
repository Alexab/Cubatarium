"""Join finite sea-profile oracle, retained tests, source scope and Release artifacts."""
import copy
from pathlib import Path
import runpy
import subprocess

ctx=runpy.run_path(str(Path(__file__).with_name('n14_m05_arithmetic_verify.py')))
previous=runpy.run_path(str(Path(__file__).with_name('n14_m05_focus_envelope_verify.py')))
R=ctx['R']; B=ctx['B'].with_name('n14-m05-consumer-join-r1')
ref,read,verify,linked,outcome=(ctx[k] for k in ('ref','read','verify','linked','outcome'))
def domains(text):
    previous['domains'](text)
    assert 'repair_consumer_join policy=704 bands=81' in text

def main():
    summary=read(B/'summary.json');reg=linked(summary['registration']);contract=linked(reg['contract'])
    assert ctx['source_snapshot'](R)==reg['source']
    verify(reg['driver']);verify(reg['transform'])
    targets=contract['targets'];assert reg['targets']==targets and len(set(targets))==10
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
    assert 'ChunkMeshCache.cpp' in log and 'Release provenance:' in log and 'warning C4244' not in log and 'warning C4267' not in log
    record=linked(summary['provenance']);ctx['validate_record'](record,reg['source'],verify(summary['canonical_executable']));ctx['validate_record'](record,reg['source'],R/'bin/Cubatarium.exe')
    changed={'src/Render/Mesh/ChunkMeshCache.cpp','src/World/Math/ChunkRepairEnvelope.h','src/World/Mesh/Contracts/MeshApplyPolicy.h','src/Test/TerrainMeshDirtySeamTest.cpp'}
    actual=set(subprocess.check_output(['git','diff','--name-only',contract['baseline_head'],'HEAD','--','src','tools','shaders','cmake','CMakeLists.txt'],cwd=R,text=True).splitlines());assert actual==changed
    prior=read(B.with_name('n14-m05-focus-envelope-r1')/'independent-verification.json');reconstructed=[]
    for item in prior['refs']:
        path=Path(item['path']);relative=path.relative_to(R).as_posix() if path.is_relative_to(R) else ''
        if relative in changed:
            raw=old(relative).encode('utf-8');matches=[x for x in (raw,raw.replace(b'\n',b'\r\n')) if ctx['hashlib'].sha256(x).hexdigest()==item['sha256'] and len(x)==item['bytes']];assert matches
            archive=B/'prior-source'/relative;archive.parent.mkdir(parents=True,exist_ok=True);assert not archive.exists();archive.write_bytes(matches[0]);reconstructed.append(dict(prior_reference=item,archive=ref(archive),commit=contract['baseline_head']))
        else:verify(item)
    for path in changed:ref(R/path)
    test=(R/'src/Test/TerrainMeshDirtySeamTest.cpp').read_text(encoding='utf-8');base=old('src/Test/TerrainMeshDirtySeamTest.cpp')
    start=test.index('void CheckRepairConsumerPolicyJoin()');end=test.index('int main()')
    prefix=test[:start].replace('#include "World/Mesh/Contracts/MeshApplyPolicy.h"\n','')
    assert prefix.rstrip()==base[:base.index('int main()')].rstrip()
    assert test[end:].replace('  CheckRepairConsumerPolicyJoin();\n','')==base[base.index('int main()'):]
    for code in ('BypassSignature=bool(*)(bool,int64_t,bool,bool,int,int,bool)','distance>=0 && distance<=4','(starvation||no_mesh||consumer) && scheduled<4','a<=b?b-a<=2:a-b<=1'):
        assert code in test,code
    path='src/World/Math/ChunkRepairEnvelope.h';helper=(R/path).read_text(encoding='utf-8');old_helper=old(path)
    a=helper.index('inline bool RepairSliceInPreferredBand');b=helper.index('inline auto RepairDependencyOrderKey',a)
    assert helper[:a]+helper[b:]==old_helper
    assert 'int64_t(slice) >= int64_t(preferred) - 2' in helper and 'int64_t(slice) <= int64_t(preferred) + 1' in helper
    path='src/World/Mesh/Contracts/MeshApplyPolicy.h';policy=(R/path).read_text(encoding='utf-8');expected=old(path)
    assert expected.count('bool hole_drain_mode, int horiz, bool fm_starvation')==1
    assert policy==expected.replace('bool hole_drain_mode, int horiz, bool fm_starvation','bool hole_drain_mode, int64_t horiz, bool fm_starvation')
    path='src/Render/Mesh/ChunkMeshCache.cpp';actual=(R/path).read_text(encoding='utf-8');original=old(path)
    a=original.index('void UChunkMeshCache::MarkDirty(glm::ivec3 chunkCoord,');b=original.index('bool UChunkMeshCache::PrioritizeVisibleLightRepairRemesh(',a);block=original[a:b]
    import re
    pattern=r'std::max\(std::abs\(chunkCoord.x - MeshFocusGroundChunk.x\),\s*std::abs\(chunkCoord.z - MeshFocusGroundChunk.z\)\)'
    assert len(re.findall(pattern,block))==6
    block=re.sub(pattern,'ChunkRepairHorizontalDistance(\n        {chunkCoord.x, chunkCoord.z}, {MeshFocusGroundChunk.x, MeshFocusGroundChunk.z})',block)
    assert block.count('int horiz = 999;')==3;block=block.replace('int horiz = 999;','int64_t horiz = 999;')
    assert block.count('const int horiz = ChunkRepairHorizontalDistance(')==2;block=block.replace('const int horiz = ChunkRepairHorizontalDistance(','const int64_t horiz = ChunkRepairHorizontalDistance(')
    assert block.count('int miss_horiz = 999;')==1;block=block.replace('int miss_horiz = 999;','int64_t miss_horiz = 999;')
    before='chunkCoord.y >= pref_cy - 2 && chunkCoord.y <= pref_cy + 1';assert block.count(before)==1;block=block.replace(before,'RepairSliceInPreferredBand(chunkCoord.y, pref_cy)')
    assert actual==original[:a]+block+original[b:]
    # Full original predicate caller is an added mandatory Release target.
    assert targets[-1]=='miss_first_mesh_class_test'
    original_test=R/'src/Test/MissFirstMeshClassTest.cpp';ref(original_test);assert original_test.read_text(encoding='utf-8')==old('src/Test/MissFirstMeshClassTest.cpp')
    patch_path=B/'reviewed-source.diff';assert not patch_path.exists();patch_path.write_bytes(subprocess.check_output(['git','diff',contract['baseline_head'],'HEAD','--','src'],cwd=R));ref(patch_path)
    negatives=[]
    for name in ('missing-consumer-domain','wrong-consumer-count','missing-old-domain','timeout'):
        try:
            if name=='timeout':bad=copy.deepcopy(unit);bad['timeout']=True;outcome(bad,1200)
            else:
                bad=domain_output.replace('repair_consumer_join policy=704 bands=81','' if name=='missing-consumer-domain' else 'repair_consumer_join policy=703 bands=81') if name!='missing-old-domain' else domain_output.replace('repair_face_coordinate_cases=4374','')
                domains(bad)
        except AssertionError:negatives.append(dict(mutation=name,rejected=True))
        else:raise AssertionError('unrejected control '+name)
    assert ctx['source_snapshot'](R)==reg['source']
    result=dict(status='PASS_SCOPED_M05_CONSUMER_JOIN_AND_RELEASE10',contract=reg['contract'],reader=ref(__file__),summary=ref(B/'summary.json'),source_sha256=reg['source']['sha256'],policy_cases=704,preferred_band_cases=81,dirty_consumer_distance_sites=6,current_Release_routes=10,canonical_Release_compilation=True,negative_controls=negatives,prior_source_reference_reconstructions=reconstructed,refs=list(ctx['REFS'].values()),C02_complete=False,M05_complete=False,N14_complete=False,full_S0_S6_complete=False,next_action='NG03 final seven-family numeric/source-identity join on this corrected consumer source;C03-C08 remain open.')
    path=B/'independent-verification.json';assert not path.exists();path.write_text(ctx['json'].dumps(result,indent=2)+'\n',encoding='utf-8');print(result['status'])
if __name__=='__main__':main()
