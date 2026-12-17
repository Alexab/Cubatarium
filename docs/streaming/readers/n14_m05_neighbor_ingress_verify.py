"""Bind all15 coordinator neighbor expressions to checked geometry and retention branches."""
from pathlib import Path
import re
import runpy
import subprocess

ctx=runpy.run_path(str(Path(__file__).with_name('n14_m05_arithmetic_verify.py')))
policy=runpy.run_path(str(Path(__file__).with_name('n14_m05_policy_distance_verify.py')))
R=ctx['R'];B=ctx['B'].with_name('n14-m05-neighbor-ingress-r1')
ref,read,verify,linked,outcome=(ctx[k] for k in ('ref','read','verify','linked','outcome'))
def domains(text):
    policy['domains'](text)
    assert 'repair_distance_source_protocol_cases=11 compatible=9 extended=2' in text
    assert 'repair_face_coordinate_cases=4374' in text


def main():
    summary=read(B/'summary.json');assert summary['status']=='PASS_M05_POLICY_DISTANCE8_AND_CANONICAL_BUILD_REQUIRES_INDEPENDENT_JOIN'
    reg=linked(summary['registration']);assert ctx['source_snapshot'](R)==reg['source']
    contract=linked(reg['contract']);prior=linked(reg['prior_distance_verification']);witness=linked(reg['prior_distance_witness'])
    assert prior['source_protocol_width_join_complete'] and witness['source_protocol_width_join_complete']
    for k in ('driver','adapter','parent_policy_contract','transform'):verify(reg[k])
    def old(path):return subprocess.check_output(['git','show',contract['baseline_head']+':'+path],cwd=R).decode('utf-8').replace('\r\n','\n')
    reconstructed=[]
    changed_sources={'src/Test/TerrainMeshDirtySeamTest.cpp','src/World/Streaming/ChunkEmergeCoordinator.cpp'}
    for item in prior['refs']:
        path=Path(item['path'])
        relative=path.relative_to(R).as_posix() if path.is_relative_to(R) else ''
        if relative in changed_sources:
            raw=old(relative).encode('utf-8');matches=[b for b in (raw,raw.replace(b'\n',b'\r\n')) if ctx['hashlib'].sha256(b).hexdigest()==item['sha256'] and len(b)==item['bytes']];assert matches
            archive=B/'prior-source'/relative;archive.parent.mkdir(parents=True,exist_ok=True);assert not archive.exists();archive.write_bytes(matches[0]);reconstructed.append(dict(prior_reference=item,archive=ref(archive),commit=contract['baseline_head']))
        else:verify(item)
    assert len(reconstructed)==2
    unit=linked(summary['unit_build']);outcome(unit,1200);targets=contract['targets']
    assert len(targets)==8 and unit['command']==['cmake','--build','build/desktop-msvc','--config','Release','--target',*targets,'--parallel','8']
    assert [r['target'] for r in summary['rows']]==targets
    silent={'relight_install_planner_test','mark_relit_characterization_test','mark_relit_integration_test'}
    for row in summary['rows']:
        verify(row['executable']);v=linked(row['outcome']);outcome(v,1200);assert v['command']==[row['executable']['path']]
        text=Path(v['stdout']['path']).read_text(encoding='utf-8')
        if row['target']=='terrain_mesh_dirty_seam_test':domains(text);domain_output=text
        if row['target'] in silent:assert not text.strip() and not Path(v['stderr']['path']).read_text(encoding='utf-8').strip()
        else:assert text.strip()
    canonical=linked(summary['canonical_build']);outcome(canonical,2400)
    assert canonical['command'][1:]==['-B','tools/release_build_with_provenance.py']
    log=Path(canonical['stdout']['path']).read_text(encoding='utf-8-sig');assert 'ChunkEmergeCoordinator.cpp' in log and 'Release provenance:' in log and 'warning C4244' not in log and 'warning C4267' not in log
    record=linked(summary['provenance']);ctx['validate_record'](record,reg['source'],verify(summary['canonical_executable']));ctx['validate_record'](record,reg['source'],R/'bin/Cubatarium.exe')
    path='src/World/Streaming/ChunkEmergeCoordinator.cpp';expected=old(path)
    replacements=[
      ('        const glm::ivec3 peer = coord + ChunkMeshFaceNeighborDelta(face);','        const auto checked_face_peer = OffsetChunkForRepair(coord, ChunkMeshFaceNeighborDelta(face));\n        if (!checked_face_peer)\n          continue; // Unknown peer leaves this face debt at its actual producer.\n        const glm::ivec3 peer = *checked_face_peer;',1),
      ('            if (!chunks.HasChunk(peer + ChunkMeshFaceNeighborDelta(neighbor_face)))','            const auto checked_halo_peer = OffsetChunkForRepair(peer, ChunkMeshFaceNeighborDelta(neighbor_face));\n            if (!checked_halo_peer || !chunks.HasChunk(*checked_halo_peer))',1),
      ('          const glm::ivec3 nb = hidden + d;','          const auto checked_hidden_neighbor = OffsetChunkForRepair(hidden, d);\n          if (!checked_hidden_neighbor)\n            continue;\n          const glm::ivec3 nb = *checked_hidden_neighbor;',1),
      ('              if (mesh_service.HasDrawableGreedyMesh(peer + d))','              const auto checked_overlay_neighbor = OffsetChunkForRepair(peer, d);\n              if (!checked_overlay_neighbor)\n                continue;\n              if (mesh_service.HasDrawableGreedyMesh(*checked_overlay_neighbor))',1),
      ('                const UChunk *face_peer = chunk_manager.GetChunk(peer + d);','                const UChunk *face_peer = chunk_manager.GetChunk(*checked_overlay_neighbor);',1),
      ('                    overlay_demand.Find(peer + d);','                    overlay_demand.Find(*checked_overlay_neighbor);',1),
      ('          auto peer_cov_gen = [&](glm::ivec3 peer) -> uint64_t\n          {\n            bind_current_identity(peer);\n            return PublishedCoverageGeneration(demand, peer);\n          };','          auto peer_cov_gen = [&](const std::optional<glm::ivec3> &peer) -> uint64_t\n          {\n            if (!peer)\n              return 0; // Unknown generation; the face debt is not satisfied.\n            bind_current_identity(*peer);\n            return PublishedCoverageGeneration(demand, *peer);\n          };',1),
      ('                peer_cov_gen(chunk_coord + ChunkMeshFaceNeighborDelta(f));','                peer_cov_gen(OffsetChunkForRepair(chunk_coord, ChunkMeshFaceNeighborDelta(f)));',1),
      ('              const glm::ivec3 peer = n + ChunkMeshFaceNeighborDelta(f);\n              published_peer_gen[f] = PublishedCoverageGeneration(demand, peer);','              const auto checked_manifest_peer = OffsetChunkForRepair(n, ChunkMeshFaceNeighborDelta(f));\n              published_peer_gen[f] = checked_manifest_peer\n                  ? PublishedCoverageGeneration(demand, *checked_manifest_peer) : 0;',1),
      ('              const glm::ivec3 target = chunk_coord + glm::ivec3(0, dy, 0);','              const auto checked_vertical_target = OffsetChunkForRepair(chunk_coord, {0,dy,0});\n              if (!checked_vertical_target)\n                continue;\n              const glm::ivec3 target = *checked_vertical_target;',1),
      ('              if (!world_ref.GetBlockWorld().GetChunkManager().GetChunk(\n                      chunk_coord + ChunkMeshFaceNeighborDelta(f)))','              const auto checked_coverage_peer = OffsetChunkForRepair(chunk_coord, ChunkMeshFaceNeighborDelta(f));\n              if (!checked_coverage_peer || !world_ref.GetBlockWorld().GetChunkManager().GetChunk(*checked_coverage_peer))',2)]
    for before,after,count in replacements:assert expected.count(before)==count;expected=expected.replace(before,after)
    pattern=r'(?P<indent> *)const glm::ivec3 n = chunk_coord \+ d;';assert len(list(re.finditer(pattern,expected)))==4
    expected=re.sub(pattern,lambda m:m['indent']+'const auto checked_peer_coord = OffsetChunkForRepair(chunk_coord, d);\n'+m['indent']+'if (!checked_peer_coord)\n'+m['indent']+'  continue;\n'+m['indent']+'const glm::ivec3 n = *checked_peer_coord;',expected)
    actual=(R/path).read_text(encoding='utf-8');ref(R/path);assert actual==expected
    mapping=read(R/contract['source_map']);selected=[mapping['numeric_transform_candidates'][i-1] for i in contract['candidate_ids']];assert len(selected)==15
    assert all(x['expression'] not in actual for x in selected)
    # Exact rest-of-function equality above preserves the producer front,
    # membership,face bits and original all-peers false/zero-unknown behavior.
    assert 'if (!checked_face_peer)\n          continue;' in actual
    assert 'if (updated && updated->face_debt_mask != 0)' in actual and 'PendingFaceDebtRepairs_.push_back(coord);' in actual
    assert actual.count('checked_coverage_peer || !world_ref')==2
    test=R/'src/Test/TerrainMeshDirtySeamTest.cpp';ref(test);text=test.read_text(encoding='utf-8')
    assert text[text.index('int main()'):].replace('  CheckRepairFaceCoordinateDomains();\n','')==old('src/Test/TerrainMeshDirtySeamTest.cpp')[old('src/Test/TerrainMeshDirtySeamTest.cpp').index('int main()'):]
    assert 'ChunkMeshFaceNeighborDelta(face)' in text and 'ChunkMeshFaceIndexForDelta(delta)==face' in text and 'OffsetChunkForRepair(*neighbor,-delta)' in text
    changed=subprocess.check_output(['git','diff','--name-only',contract['baseline_head'],'HEAD','--','src','tools','shaders','cmake','CMakeLists.txt'],cwd=R,text=True).splitlines();assert changed==sorted(changed_sources)
    negatives=[]
    for name in ('missing-face-domain','wrong-face-count','missing-old-policy-domain','missing-pass'):
        bad=domain_output
        if name=='missing-face-domain':bad=bad.replace('repair_face_coordinate_cases=4374','')
        elif name=='wrong-face-count':bad=bad.replace('repair_face_coordinate_cases=4374','repair_face_coordinate_cases=4373')
        elif name=='missing-old-policy-domain':bad=bad.replace('repair_policy_distance_cases=11','')
        else:bad=bad.replace('terrain_mesh_dirty_seam_test: OK','INCOMPLETE')
        try:domains(bad)
        except AssertionError:negatives.append(dict(mutation=name,rejected=True))
        else:raise AssertionError('unrejected neighbor reader control '+name)
    assert ctx['source_snapshot'](R)==reg['source']
    result=dict(status='PASS_SCOPED_M05_CHECKED_NEIGHBOR_INGRESS15_AND_CURRENT_RELEASE8',contract=reg['contract'],reader=ref(__file__),summary=ref(B/'summary.json'),source_sha256=reg['source']['sha256'],resolved_source_candidates=contract['candidate_ids'],source_candidate_rows=selected,prior_distance_verification=reg['prior_distance_verification'],prior_source_reference_reconstructions=reconstructed,face_coordinate_cases=4374,actual_face_directions=6,unknown_peer_dispositions=contract['out_of_domain_dispositions'],queue_retention_source_proof=True,current_Release_routes=8,canonical_Release_compilation=True,negative_controls=negatives,refs=list(ctx['REFS'].values()),C02_complete=False,M05_complete=False,N14_complete=False,full_S0_S6_complete=False,next_action='Finish mapped slice/profile/block-origin conversions and remove-loop arithmetic,then full C02 source/domain join. All C03-C08 physical byte/owner/lifecycle/control/native/aggregate obligations remain mandatory.')
    path=B/'independent-verification.json';assert not path.exists();path.write_text(ctx['json'].dumps(result,indent=2)+'\n',encoding='utf-8');print(result['status'])


if __name__=='__main__':main()
