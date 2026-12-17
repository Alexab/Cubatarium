"""Verify exact wide direct comparisons without policy/record layout changes."""
import copy
from pathlib import Path
import runpy
import subprocess

ctx=runpy.run_path(str(Path(__file__).with_name('n14_m05_arithmetic_verify.py')))
R=ctx['R'];B=ctx['B'].with_name('n14-m05-direct-distance-r1')
ref,read,verify,linked,outcome=(ctx[k] for k in ('ref','read','verify','linked','outcome'))
def domains(text):
    ctx['domains'](text)
    assert 'block_band_domains lower=486 upper=486' in text
    assert 'repair_distance_domains axis=81 horizontal=6561' in text


def main():
    summary=read(B/'summary.json');assert summary['status']=='PASS_M05_FINITE_ARITHMETIC2_AND_CANONICAL_COMPILE_REQUIRES_INDEPENDENT_JOIN'
    reg=linked(summary['registration']);assert ctx['source_snapshot'](R)==reg['source']
    for k in ('driver','adapter','prior_arithmetic_contract'):verify(reg[k])
    contract=linked(reg['contract']);assert contract['candidate_ids']==[16,17,20,21,55,56,60,61]
    unit=linked(summary['unit_build']);outcome(unit,1200)
    assert unit['command']==['cmake','--build','build/desktop-msvc','--config','Release','--target','terrain_mesh_dirty_seam_test','mesh_neighbor_policy_test','--parallel','8']
    assert [r['target'] for r in summary['rows']]==['terrain_mesh_dirty_seam_test','mesh_neighbor_policy_test']
    for row in summary['rows']:
        verify(row['executable']);v=linked(row['outcome']);outcome(v,1200);assert v['command']==[row['executable']['path']]
        text=Path(v['stdout']['path']).read_text(encoding='utf-8')
        if row['target']=='terrain_mesh_dirty_seam_test':domains(text);domain_output=text
        else:assert text.rstrip().endswith('mesh_neighbor_policy_test OK')
    canonical=linked(summary['canonical_build']);outcome(canonical,2400)
    assert canonical['command'][1:]==['-B','tools/release_build_with_provenance.py']
    log=Path(canonical['stdout']['path']).read_text(encoding='utf-8-sig');assert all(s in log for s in ('ChunkEmergeCoordinator.cpp','MarkRelitInstall.cpp','Release provenance:'))
    record=linked(summary['provenance']);ctx['validate_record'](record,reg['source'],verify(summary['canonical_executable']));ctx['validate_record'](record,reg['source'],R/'bin/Cubatarium.exe')
    def old(path):return subprocess.check_output(['git','show',contract['baseline_head']+':'+path],cwd=R).decode('utf-8').replace('\r\n','\n')
    replacements={
      'src/World/Core/MarkRelitInstall.cpp':[
        ('      const int64_t horiz = ChunkRepairHorizontalDistance(\n          {coord.x,coord.z},{focus_g.x,focus_g.z});','      const int horiz = std::max(std::abs(coord.x - focus_g.x),\n                                 std::abs(coord.z - focus_g.z));',1)],
      'src/World/Streaming/ChunkEmergeCoordinator.cpp':[
        ('int64_t dx = ChunkRepairAxisDistance(coord.x, focus_ground_horiz.x);','int dx = std::abs(coord.x - focus_ground_horiz.x);',2),
        ('int64_t dz = ChunkRepairAxisDistance(coord.z, focus_ground_horiz.z);','int dz = std::abs(coord.z - focus_ground_horiz.z);',2),
        ('          const int64_t horiz = ChunkRepairHorizontalDistance(\n              {n.x,n.z},{focus_g.x,focus_g.z});','          const int horiz =\n              std::max(std::abs(n.x - focus_g.x), std::abs(n.z - focus_g.z));',1)]}
    for path,rows in replacements.items():
        projected=(R/path).read_text(encoding='utf-8');ref(R/path)
        for after,before,count in rows:assert projected.count(after)==count;projected=projected.replace(after,before)
        assert projected==old(path),path
    header=R/'src/World/Math/ChunkRepairEnvelope.h';ref(header);text=header.read_text(encoding='utf-8')
    assert 'const int64_t delta=int64_t(first)-second;' in text and 'return delta<0?-delta:delta;' in text
    start=text.index('inline int64_t ChunkRepairAxisDistance');end=text.index('// Expand toward the world bound')
    assert text[:start]+text[end:]==old('src/World/Math/ChunkRepairEnvelope.h')
    test=R/'src/Test/TerrainMeshDirtySeamTest.cpp';ref(test);text=test.read_text(encoding='utf-8')
    assert text[text.index('int main()'):].replace('  CheckRepairDistanceDomains();\n','')==old('src/Test/TerrainMeshDirtySeamTest.cpp')[old('src/Test/TerrainMeshDirtySeamTest.cpp').index('int main()'):]
    assert 'uint32_t(a)^0x80000000u' in text and 'uint32_t(b)^0x80000000u' in text and '==4294967295LL' in text
    changed=subprocess.check_output(['git','diff','--name-only',contract['baseline_head'],'HEAD','--','src','tools','shaders','cmake','CMakeLists.txt'],cwd=R,text=True).splitlines()
    assert changed==['src/Test/TerrainMeshDirtySeamTest.cpp','src/World/Core/MarkRelitInstall.cpp','src/World/Math/ChunkRepairEnvelope.h','src/World/Streaming/ChunkEmergeCoordinator.cpp']
    mapping=read(R/contract['source_map']);selected=[mapping['numeric_transform_candidates'][i-1] for i in contract['candidate_ids']]
    assert len(selected)==8 and all(x['expression'].startswith('std::abs') for x in selected)
    negatives=[]
    for name in ('missing-distance-domains','wrong-axis-count','wrong-horizontal-count','timeout'):
        try:
            if name=='timeout':bad=copy.deepcopy(unit);bad['timeout']=True;outcome(bad,1200)
            elif name=='missing-distance-domains':domains('terrain_mesh_dirty_seam_test: OK')
            elif name=='wrong-axis-count':domains(domain_output.replace('axis=81','axis=80'))
            else:domains(domain_output.replace('horizontal=6561','horizontal=6560'))
        except AssertionError:negatives.append(dict(mutation=name,rejected=True))
        else:raise AssertionError('unrejected direct-distance control '+name)
    assert ctx['source_snapshot'](R)==reg['source']
    result=dict(status='PASS_SCOPED_M05_EXACT_DIRECT_DISTANCE_AND_CURRENT_RELEASE',contract=reg['contract'],reader=ref(__file__),original_reader=ref(Path(__file__).with_name('n14_m05_arithmetic_verify.py')),summary=ref(B/'summary.json'),source_sha256=reg['source']['sha256'],resolved_source_candidates=contract['candidate_ids'],source_candidate_rows=selected,axis_cases=81,horizontal_cases=6561,comparison_radii=contract['finite_checks']['comparison_radii'],maximum_exact_distance=4294967295,unit_routes=2,canonical_Release_compilation=True,original_assertions_preserved=True,negative_controls=negatives,refs=list(ctx['REFS'].values()),C02_complete=False,M05_complete=False,N14_complete=False,full_S0_S6_complete=False,remaining='Other policy-distance consumers,neighbor/slice qualification,physical repair ownership/lifecycle/controls/native dependencies and M05 aggregate. No current native runtime inference.')
    path=B/'independent-verification.json';assert not path.exists();path.write_text(ctx['json'].dumps(result,indent=2)+'\n',encoding='utf-8');print(result['status'])


if __name__=='__main__':main()
