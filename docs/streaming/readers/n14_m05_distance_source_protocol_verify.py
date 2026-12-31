"""Join wide source observation to preserved legacy words and current policy checks."""
from pathlib import Path
import runpy
import subprocess

ctx=runpy.run_path(str(Path(__file__).with_name('n14_m05_arithmetic_verify.py')))
policy=runpy.run_path(str(Path(__file__).with_name('n14_m05_policy_distance_verify.py')))
R=ctx['R'];B=ctx['B'].with_name('n14-m05-distance-source-protocol-r1')
ref,read,verify,linked,outcome=(ctx[k] for k in ('ref','read','verify','linked','outcome'))
def domains(text):
    policy['domains'](text)
    assert 'repair_distance_source_protocol_cases=11 compatible=9 extended=2' in text


def main():
    summary=read(B/'summary.json');assert summary['status']=='PASS_M05_POLICY_DISTANCE8_AND_CANONICAL_BUILD_REQUIRES_INDEPENDENT_JOIN'
    reg=linked(summary['registration']);assert ctx['source_snapshot'](R)==reg['source']
    contract=linked(reg['contract']);prior=linked(reg['prior_policy_verification']);witness=linked(reg['prior_policy_witness'])
    assert prior['status']=='PASS_SCOPED_M05_CONNECTED_POLICY_DISTANCE38_AND_CURRENT_RELEASE' and witness['source_protocol_width_join_pending']
    for k in ('driver','adapter','parent_policy_contract','transform'):verify(reg[k])
    def old(path):return subprocess.check_output(['git','show',contract['baseline_head']+':'+path],cwd=R).decode('utf-8').replace('\r\n','\n')
    historic=[]
    for item in prior['refs']:
        path=Path(item['path'])
        if path==R/'src/Test/TerrainMeshDirtySeamTest.cpp':
            raw=old('src/Test/TerrainMeshDirtySeamTest.cpp').encode('utf-8')
            variants=[raw,raw.replace(b'\n',b'\r\n')]
            matches=[b for b in variants if ctx['hashlib'].sha256(b).hexdigest()==item['sha256'] and len(b)==item['bytes']];assert matches
            archive=B/'prior-TerrainMeshDirtySeamTest.cpp';assert not archive.exists();archive.write_bytes(matches[0]);historic.append(dict(prior_reference=item,archive=ref(archive),commit=contract['baseline_head']))
        else:verify(item)
    assert len(historic)==1
    unit=linked(summary['unit_build']);outcome(unit,1200);targets=contract['targets']
    assert len(targets)==8 and unit['command']==['cmake','--build','build/desktop-msvc','--config','Release','--target',*targets,'--parallel','8']
    assert [r['target'] for r in summary['rows']]==targets
    silent={v['target']:v for v in prior['original_silent_test_gates']}
    for row in summary['rows']:
        verify(row['executable']);v=linked(row['outcome']);outcome(v,1200);assert v['command']==[row['executable']['path']]
        text=Path(v['stdout']['path']).read_text(encoding='utf-8')
        if row['target']=='terrain_mesh_dirty_seam_test':domains(text);domain_output=text
        if row['target'] in silent:verify(silent[row['target']]['source']);assert not text.strip() and not Path(v['stderr']['path']).read_text(encoding='utf-8').strip()
        else:assert text.strip()
    canonical=linked(summary['canonical_build']);outcome(canonical,2400)
    assert canonical['command'][1:]==['-B','tools/release_build_with_provenance.py']
    log=Path(canonical['stdout']['path']).read_text(encoding='utf-8-sig');assert 'Release provenance:' in log and 'warning C4244' not in log and 'warning C4267' not in log
    record=linked(summary['provenance']);ctx['validate_record'](record,reg['source'],verify(summary['canonical_executable']));ctx['validate_record'](record,reg['source'],R/'bin/Cubatarium.exe')
    header=R/'src/World/Streaming/ColumnRecordProducerProtocol.h';ref(header);text=header.read_text(encoding='utf-8')
    start=text.index('  void AddFocusDistance(int64_t distance)');end=text.index('  void Position(',start);extension=text[start:end]
    assert 'Add(static_cast<uint32_t>(distance));' in extension and 'distance<std::numeric_limits<int>::min()||distance>std::numeric_limits<int>::max()' in extension
    assert 'Add(0x4453543634ull);' in extension and 'Add(static_cast<uint64_t>(distance));' in extension and 'Count(' not in extension
    projected=(text[:start]+text[end:]).replace('#include <limits>\n','').replace('out.AddFocusDistance(p.focus_horiz);','out.Add(static_cast<uint32_t>(p.focus_horiz));')
    assert projected==old('src/World/Streaming/ColumnRecordProducerProtocol.h')
    test=R/'src/Test/TerrainMeshDirtySeamTest.cpp';ref(test);text=test.read_text(encoding='utf-8')
    assert text[text.index('int main()'):].replace('  CheckRepairDistanceSourceProtocol();\n','')==old('src/Test/TerrainMeshDirtySeamTest.cpp')[old('src/Test/TerrainMeshDirtySeamTest.cpp').index('int main()'):]
    assert 'static_assert(sizeof(Protocol)==24)' in text and 'legacy.Add(static_cast<uint32_t>(distance));current.AddFocusDistance(distance);' in text
    assert 'const auto protocol=Protocol::Input(input);' in text and 'protocol.items==1&&protocol.known' in text and 'unknown.value!=far.value' in text
    changed=subprocess.check_output(['git','diff','--name-only',contract['baseline_head'],'HEAD','--','src','tools','shaders','cmake','CMakeLists.txt'],cwd=R,text=True).splitlines()
    assert changed==['src/Test/TerrainMeshDirtySeamTest.cpp','src/World/Streaming/ColumnRecordProducerProtocol.h']
    negatives=[]
    for name in ('missing-protocol-cases','legacy-count','extension-count','protocol-case-count'):
        bad=domain_output
        if name=='missing-protocol-cases':bad=bad.replace('repair_distance_source_protocol_cases=11 compatible=9 extended=2','')
        elif name=='legacy-count':bad=bad.replace('compatible=9','compatible=8')
        elif name=='extension-count':bad=bad.replace('extended=2','extended=1')
        else:bad=bad.replace('protocol_cases=11','protocol_cases=10')
        try:domains(bad)
        except AssertionError:negatives.append(dict(mutation=name,rejected=True))
        else:raise AssertionError('unrejected source-protocol reader mutation '+name)
    assert ctx['source_snapshot'](R)==reg['source']
    result=dict(status='PASS_SCOPED_M05_WIDE_DISTANCE_SOURCE_PROTOCOL_AND_CURRENT_RELEASE8',contract=reg['contract'],reader=ref(__file__),summary=ref(B/'summary.json'),source_sha256=reg['source']['sha256'],prior_policy_verification=reg['prior_policy_verification'],prior_policy_witness=reg['prior_policy_witness'],prior_source_reference_reconstruction=historic,legacy_compatible_cases=9,extended_cases=2,actual_Input_cases=11,protocol_inline_bytes=24,items_and_known_preserved=True,source_protocol_width_join_complete=True,current_Release_routes=8,canonical_Release_compilation=True,negative_controls=negatives,refs=list(ctx['REFS'].values()),C02_complete=False,M05_complete=False,N14_complete=False,full_S0_S6_complete=False,next_action='Checked neighbor and slice/profile transforms;then complete C02 and all C03-C08 actual ownership/lifecycle/control/native/aggregate obligations. No full runtime qualification inferred.')
    path=B/'independent-verification.json';assert not path.exists();path.write_text(ctx['json'].dumps(result,indent=2)+'\n',encoding='utf-8');print(result['status'])


if __name__=='__main__':main()
