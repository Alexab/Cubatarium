"""Independent frozen arithmetic-domain, production-call and build join."""
import copy
import hashlib
import json
from pathlib import Path
import subprocess
import sys

R=Path(__file__).resolve().parents[3];B=R/'build/desktop-msvc/s4-blockmerge-source/n14-m05-arithmetic-r1'
sys.path.insert(0,str(R/'tools'))
from engine_build_provenance import source_snapshot,validate_record
REFS={}
def ref(p):
    p=Path(p);b=p.read_bytes();v=dict(path=str(p),sha256=hashlib.sha256(b).hexdigest(),bytes=len(b));REFS[v['path']]=v;return v
def read(p):ref(p);return json.loads(Path(p).read_text(encoding='utf-8-sig'))
def verify(v):assert ref(v['path'])==v,v['path'];return Path(v['path'])
def linked(v):return read(verify(v))
def outcome(v,limit):
    assert v['exit_code']==0 and not v['timeout'] and 0<v['seconds']<=limit
    for k in ('stdout','stderr'):verify(v[k])
def domains(text):
    assert 'repair_domains horizontal=162 seamed=1620 offsets=19683' in text
    assert text.rstrip().endswith('terrain_mesh_dirty_seam_test: OK')


def main():
    summary=read(B/'summary.json');assert summary['status']=='PASS_M05_FINITE_ARITHMETIC2_AND_CANONICAL_COMPILE_REQUIRES_INDEPENDENT_JOIN'
    reg=linked(summary['registration']);assert source_snapshot(R)==reg['source']
    verify(reg['driver']);contract=linked(reg['contract']);assert contract['path']=='S4.02/A05/N14/M05/C02'
    assert contract['finite_checks']['seamed_domains']==1620 and contract['finite_checks']['offset_domains']==19683
    unit_build=linked(summary['unit_build']);outcome(unit_build,1200)
    assert unit_build['command']==['cmake','--build','build/desktop-msvc','--config','Release','--target','terrain_mesh_dirty_seam_test','mesh_neighbor_policy_test','--parallel','8']
    assert [x['target'] for x in summary['rows']]==['terrain_mesh_dirty_seam_test','mesh_neighbor_policy_test']
    for row in summary['rows']:
        verify(row['executable']);v=linked(row['outcome']);outcome(v,1200);assert v['command']==[row['executable']['path']]
        text=Path(v['stdout']['path']).read_text(encoding='utf-8')
        if row['target']=='terrain_mesh_dirty_seam_test':domains(text);domain_output=text
        else:assert text.rstrip().endswith('mesh_neighbor_policy_test OK')
    canonical=linked(summary['canonical_build']);outcome(canonical,2400)
    assert canonical['command'][1:]==['-B','tools/release_build_with_provenance.py']
    log=Path(canonical['stdout']['path']).read_text(encoding='utf-8-sig')
    assert 'ChunkMeshCache.cpp' in log and 'WorldMeshService.cpp' in log and 'Release provenance:' in log
    record=linked(summary['provenance']);validate_record(record,reg['source'],verify(summary['canonical_executable']));validate_record(record,reg['source'],R/'bin/Cubatarium.exe')
    expected=['src/Render/Mesh/ChunkMeshCache.cpp','src/Test/TerrainMeshDirtySeamTest.cpp','src/World/Math/ChunkRepairEnvelope.h','src/World/Mesh/WorldMeshService.cpp']
    changed=subprocess.check_output(['git','diff','--name-only',contract['baseline_head'],'HEAD','--','src','tools','shaders','cmake','CMakeLists.txt'],cwd=R,text=True).splitlines();assert changed==expected
    contents={p:(R/p).read_text(encoding='utf-8') for p in expected}
    for p in expected:ref(R/p)
    service=contents['src/World/Mesh/WorldMeshService.cpp'];cache=contents['src/Render/Mesh/ChunkMeshCache.cpp'];helper=contents['src/World/Math/ChunkRepairEnvelope.h'];test=contents['src/Test/TerrainMeshDirtySeamTest.cpp']
    assert service.count('ForEachSeamedRepairSlice(')==2
    assert 'ForEachHorizontalRepairColumn(ground_chunk_coord, include_neighbors,' in cache
    assert 'MeshRepairNeighborOffset(dependent_coord, changed_coord)' in cache
    assert 'OffsetChunkForRepair(changed_coord, {dx,dy,dz})' in cache and 'OffsetChunkForRepair(chunk_coord, offset)' in cache
    assert 'return PublishedLightHaloState::Unavailable;' in cache[cache.index('const auto neighbor_coord = OffsetChunkForRepair(chunk_coord, offset);'):][:350]
    assert 'int64_t(changed.x)-dependent.x' in helper and 'int64_t(coord.x)+offset.x' in helper and 'if(min_y>max_y)return;' in helper
    assert 'for(int64_t cy=first;cy<=last;++cy)' in helper
    original=subprocess.check_output(['git','show',contract['baseline_head']+':src/Test/TerrainMeshDirtySeamTest.cpp'],cwd=R).decode('utf-8').replace('\r\n','\n')
    assert test[test.index('int main()'):].replace('  CheckSignedRepairDomains();\n','')==original[original.index('int main()'):]
    assert 'ForEachSeamedRepairSlice(ground_chunk_coord, min_y, max_y,' in test
    # Old mirrored test traversal was removed. The oracle uses independently
    # widened absolute bounds and signed remainder floor division.
    assert 'value/width-(value%width<0?1:0)' in test and 'int64_t cx=int64_t(x)-radius' in test
    negatives=[]
    for name in ('missing-domains','wrong-domain-count','missing-test-pass','timeout'):
        try:
            if name=='timeout':bad=copy.deepcopy(unit_build);bad['timeout']=True;outcome(bad,1200)
            elif name=='missing-domains':domains('terrain_mesh_dirty_seam_test: OK')
            elif name=='wrong-domain-count':domains(domain_output.replace('19683','19682'))
            else:domains(domain_output.replace('terrain_mesh_dirty_seam_test: OK','INCOMPLETE'))
        except AssertionError:negatives.append(dict(mutation=name,rejected=True))
        else:raise AssertionError('unrejected arithmetic reader control '+name)
    assert source_snapshot(R)==reg['source']
    result=dict(status='PASS_SCOPED_M05_REPAIR_ARITHMETIC_DOMAINS_AND_CANONICAL_COMPILE',contract=reg['contract'],reader=ref(__file__),summary=ref(B/'summary.json'),source_sha256=reg['source']['sha256'],production_source_delta=changed,finite_domains=dict(horizontal=162,seamed=1620,offsets=19683),unit_routes=2,canonical_Release_compilation=True,original_seam_assertions_preserved=True,negative_reader_controls=negatives,refs=list(REFS.values()),C02_complete=False,M05_complete=False,N14_complete=False,full_S0_S6_complete=False,remaining='Complete coordinator/MarkRelit coordinate/source owner map and arithmetic;actual queue/physical successor and lifecycle9 joins;full owner costs/controls;current native dependency qualification and M05 aggregate. Arithmetic tests and a build do not prove native runtime.')
    path=B/'independent-verification.json';assert not path.exists();path.write_text(json.dumps(result,indent=2)+'\n',encoding='utf-8');print(result['status'])


if __name__=='__main__':main()
