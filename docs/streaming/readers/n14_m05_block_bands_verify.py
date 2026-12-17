"""Join eight actual block-band expressions to Release domains and canonical build."""
import copy
from pathlib import Path
import runpy
import subprocess

ctx=runpy.run_path(str(Path(__file__).with_name('n14_m05_arithmetic_verify.py')))
R=ctx['R'];B=ctx['B'].with_name('n14-m05-block-bands-r1')
ref,read,verify,linked,outcome=(ctx[k] for k in ('ref','read','verify','linked','outcome'))


def domains(text):
    ctx['domains'](text)
    assert 'block_band_domains lower=486 upper=486' in text


def main():
    summary=read(B/'summary.json');assert summary['status']=='PASS_M05_FINITE_ARITHMETIC2_AND_CANONICAL_COMPILE_REQUIRES_INDEPENDENT_JOIN'
    reg=linked(summary['registration']);assert ctx['source_snapshot'](R)==reg['source']
    for k in ('driver','adapter','prior_arithmetic_contract'):verify(reg[k])
    contract=linked(reg['contract']);assert contract['candidate_ids']==[10,11,62,63,66,67,68,69]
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
    changes={
      'src/World/Streaming/ChunkEmergeCoordinator.cpp':[
        ('std::max(procedural.MinHeight, sea - CHUNK_SIZE)','RepairBlockBandLower(sea, CHUNK_SIZE, procedural.MinHeight)',1),
        ('std::min(procedural.MaxHeight, sea + CHUNK_SIZE)','RepairBlockBandUpper(sea, CHUNK_SIZE, procedural.MaxHeight)',1)],
      'src/World/Core/MarkRelitInstall.cpp':[
        ('std::max(ProceduralTemplate.MinHeight, sea - CHUNK_SIZE)','RepairBlockBandLower(sea, CHUNK_SIZE, ProceduralTemplate.MinHeight)',2),
        ('std::min(max_y, sea + CHUNK_SIZE * 2)','RepairBlockBandUpper(sea, CHUNK_SIZE * 2, max_y)',1),
        ('std::max(ProceduralTemplate.MinHeight, band.min_y - 1)','RepairBlockBandLower(band.min_y, 1, ProceduralTemplate.MinHeight)',1),
        ('std::min(column_max_y, band.max_y + 1)','RepairBlockBandUpper(band.max_y, 1, column_max_y)',1),
        ('std::min(column_max_y, sea + CHUNK_SIZE * 2)','RepairBlockBandUpper(sea, CHUNK_SIZE * 2, column_max_y)',1)]}
    def old(path):return subprocess.check_output(['git','show',contract['baseline_head']+':'+path],cwd=R).decode('utf-8').replace('\r\n','\n')
    for path,rows in changes.items():
        projected=(R/path).read_text(encoding='utf-8');ref(R/path)
        assert projected.count('#include "World/Math/ChunkRepairEnvelope.h"')==1
        projected=projected.replace('#include "World/Math/ChunkRepairEnvelope.h"\n','')
        for before,after,count in rows:assert projected.count(after)==count;projected=projected.replace(after,before)
        assert projected==old(path),path
    header=R/'src/World/Math/ChunkRepairEnvelope.h';ref(header);text=header.read_text(encoding='utf-8')
    assert 'int(std::max<int64_t>(world_min,int64_t(boundary)-std::max(0,padding)))' in text
    assert 'int(std::min<int64_t>(world_max,int64_t(boundary)+std::max(0,padding)))' in text
    start=text.index('// Expand toward the world bound');end=text.index('// Chunk keys use signed int components.')
    assert (text[:start]+text[end:]).replace('#include <algorithm>\n','')==old('src/World/Math/ChunkRepairEnvelope.h')
    test=R/'src/Test/TerrainMeshDirtySeamTest.cpp';ref(test);text=test.read_text(encoding='utf-8')
    assert text[text.index('int main()'):].replace('  CheckBlockBandDomains();\n','')==old('src/Test/TerrainMeshDirtySeamTest.cpp')[old('src/Test/TerrainMeshDirtySeamTest.cpp').index('int main()'):]
    changed=subprocess.check_output(['git','diff','--name-only',contract['baseline_head'],'HEAD','--','src','tools','shaders','cmake','CMakeLists.txt'],cwd=R,text=True).splitlines()
    assert changed==['src/Test/TerrainMeshDirtySeamTest.cpp','src/World/Core/MarkRelitInstall.cpp','src/World/Math/ChunkRepairEnvelope.h','src/World/Streaming/ChunkEmergeCoordinator.cpp']
    mapping=read(R/contract['source_map']);selected=[mapping['numeric_transform_candidates'][i-1] for i in contract['candidate_ids']]
    assert len(selected)==8 and all('sea ' in x['expression'] or 'band.' in x['expression'] for x in selected)
    negatives=[]
    for name in ('missing-block-domains','wrong-lower-count','wrong-upper-count','timeout'):
        try:
            if name=='timeout':bad=copy.deepcopy(unit);bad['timeout']=True;outcome(bad,1200)
            elif name=='missing-block-domains':domains('terrain_mesh_dirty_seam_test: OK')
            elif name=='wrong-lower-count':domains(domain_output.replace('lower=486','lower=485'))
            else:domains(domain_output.replace('upper=486','upper=485'))
        except AssertionError:negatives.append(dict(mutation=name,rejected=True))
        else:raise AssertionError('unrejected block-band control '+name)
    assert ctx['source_snapshot'](R)==reg['source']
    result=dict(status='PASS_SCOPED_M05_EIGHT_BLOCK_BANDS_AND_CURRENT_RELEASE',contract=reg['contract'],reader=ref(__file__),original_reader=ref(Path(__file__).with_name('n14_m05_arithmetic_verify.py')),summary=ref(B/'summary.json'),source_sha256=reg['source']['sha256'],resolved_source_candidates=contract['candidate_ids'],source_candidate_rows=selected,lower_cases=486,upper_cases=486,retained_domains=dict(horizontal=162,seamed=1620,offsets=19683),unit_routes=2,canonical_Release_compilation=True,original_assertions_preserved=True,negative_controls=negatives,refs=list(ctx['REFS'].values()),C02_complete=False,M05_complete=False,N14_complete=False,full_S0_S6_complete=False,remaining='Remaining distance/neighbor/slice qualification,physical repair ownership/lifecycle/controls/native dependencies and M05 aggregate unchanged. No current native runtime claim.')
    path=B/'independent-verification.json';assert not path.exists();path.write_text(ctx['json'].dumps(result,indent=2)+'\n',encoding='utf-8');print(result['status'])


if __name__=='__main__':main()
