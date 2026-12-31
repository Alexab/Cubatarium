"""Join all38 expressions and connected wide policy inputs to eight Release routes."""
import copy
from pathlib import Path
import re
import runpy
import subprocess

ctx=runpy.run_path(str(Path(__file__).with_name('n14_m05_arithmetic_verify.py')))
R=ctx['R'];B=ctx['B'].with_name('n14-m05-policy-distance-r1')
ref,read,verify,linked,outcome=(ctx[k] for k in ('ref','read','verify','linked','outcome'))
def domains(text):
    ctx['domains'](text)
    for line in ('block_band_domains lower=486 upper=486','repair_distance_domains axis=81 horizontal=6561','repair_policy_distance_cases=11'):assert line in text


def main():
    summary=read(B/'summary.json');assert summary['status']=='PASS_M05_POLICY_DISTANCE8_AND_CANONICAL_BUILD_REQUIRES_INDEPENDENT_JOIN'
    reg=linked(summary['registration']);assert ctx['source_snapshot'](R)==reg['source']
    contract=linked(reg['contract']);verify(reg['driver']);transform=linked(reg['transform']);targets=contract['targets']
    assert reg['targets']==targets and len(targets)==8
    unit=linked(summary['unit_build']);outcome(unit,1200)
    assert unit['command']==['cmake','--build','build/desktop-msvc','--config','Release','--target',*targets,'--parallel','8']
    assert [r['target'] for r in summary['rows']]==targets
    silent_sources={'relight_install_planner_test':'RelightInstallPlannerTest.cpp',
                    'mark_relit_characterization_test':'MarkRelitCharacterizationTest.cpp',
                    'mark_relit_integration_test':'MarkRelitIntegrationTest.cpp'}
    original_test_gates=[]
    gate_map=read(B/'silent-original-test-gate-map.json')
    original_counts={'relight_install_planner_test':16,'mark_relit_characterization_test':27,'mark_relit_integration_test':3}
    for row in summary['rows']:
        verify(row['executable']);v=linked(row['outcome']);outcome(v,1200);assert v['command']==[row['executable']['path']]
        text=Path(v['stdout']['path']).read_text(encoding='utf-8')
        if row['target']=='terrain_mesh_dirty_seam_test':domains(text);domain_output=text
        if row['target'] in silent_sources:
            path='src/Test/'+silent_sources[row['target']];source=(R/path).read_text(encoding='utf-8');ref(R/path)
            baseline=subprocess.check_output(['git','show',contract['baseline_head']+':'+path],cwd=R).decode('utf-8').replace('\r\n','\n')
            assert source==baseline and 'static void Expect(bool cond, const char *msg)' in source
            assert '++failures;' in source and 'if (failures != 0)' in source and 'return EXIT_FAILURE;' in source and 'return EXIT_SUCCESS;' in source
            assert source.count('Expect(')-1==original_counts[row['target']] and 'NDEBUG' not in source
            assert not text.strip() and not Path(v['stderr']['path']).read_text(encoding='utf-8').strip()
            original_test_gates.append(dict(target=row['target'],source=ref(R/path),gate='ACTIVE_CUSTOM_EXPECT_FAILURE_COUNTER_AND_PROCESS_EXIT',checks=source.count('Expect(')-1))
        else:assert text.strip(),row['target']
    canonical=linked(summary['canonical_build']);outcome(canonical,2400)
    assert canonical['command'][1:]==['-B','tools/release_build_with_provenance.py']
    log=Path(canonical['stdout']['path']).read_text(encoding='utf-8-sig');assert all(s in log for s in ('ChunkEmergeCoordinator.cpp','MarkRelitInstall.cpp','Release provenance:'))
    # This package must not introduce implicit wide->int conversions in its
    # production compile. Existing explicit score-float casts stay deliberate.
    assert 'warning C4244' not in log and 'warning C4267' not in log
    record=linked(summary['provenance']);ctx['validate_record'](record,reg['source'],verify(summary['canonical_executable']));ctx['validate_record'](record,reg['source'],R/'bin/Cubatarium.exe')
    def old(path):return subprocess.check_output(['git','show',contract['baseline_head']+':'+path],cwd=R).decode('utf-8').replace('\r\n','\n')
    pattern=re.compile(r'\bint\s+('+ '|'.join(contract['width_names']) +r')\b')
    def header_expected(path):
        text=old(path);matches=list(pattern.finditer(text));projected=pattern.sub(lambda m:'int64_t '+m[1],text)
        if '#include <cstdint>' not in projected:projected=projected.replace('#pragma once','#pragma once\n#include <cstdint>',1) if '#pragma once' in projected else '#include <cstdint>\n'+projected
        if path.endswith('/NearFovWorkPriority.h'):
            projected=projected.replace('#include <cmath>','#include <cmath>\n#include <limits>')
            projected=projected.replace('  return base + std::max(0, focus_r - horiz);','  const int64_t boosted=int64_t(base)+std::max<int64_t>(0,int64_t(focus_r)-horiz);\n  return static_cast<int>(std::clamp<int64_t>(boosted,\n      std::numeric_limits<int>::min(),std::numeric_limits<int>::max()));')
            projected=projected.replace('  const int boosted =\n      base_prio + std::max(0, focus_r - horiz);','  const int boosted=ColumnFlowFirstMeshPriority(base_prio,horiz,focus_r);')
        return projected,matches
    def check_header(path,text):
        expected,matches=header_expected(path);assert text==expected and matches and not pattern.search(text),path
    assert len(transform['header_changes'])==20 and sum(x['declarations'] for x in transform['header_changes'])==105
    for row in transform['header_changes']:
        path=row['path'];text=(R/path).read_text(encoding='utf-8');ref(R/path);check_header(path,text)
        assert len(header_expected(path)[1])==row['declarations']
    expressions=0
    for row in transform['producer_changes']:
        path=row['path'];text=old(path)
        text,n=re.subn(r'std::abs\(([\w.]+) - ([\w.]+)\)',lambda m:f'ChunkRepairAxisDistance({m[1]}, {m[2]})',text);assert n==row['distance_expressions'];expressions+=n
        names=[]
        def wide_local(m):
            if 'ChunkRepairAxisDistance(' in m[3]:names.append(m[2]);return (m[1] or '')+'int64_t '+m[2]+' = '+m[3]+';'
            return m[0]
        text=re.sub(r'\b(const\s+)?int\s+(\w+)\s*=\s*([^;]+);',wide_local,text);assert names==row['wide_locals']
        if path.endswith('/ChunkEmergeCoordinator.cpp'):text=text.replace('int nearest_miss_nh = -1;','int64_t nearest_miss_nh = -1;').replace('const int miss_h_heavy =','const int64_t miss_h_heavy =')
        actual=(R/path).read_text(encoding='utf-8');ref(R/path);assert actual==text,path
        assert not re.search(r'std::abs\(([\w.]+) - ([\w.]+)\)',actual)
        for m in re.finditer(r'\b(?:const\s+)?int\s+\w+\s*=\s*([^;]+);',actual):assert 'ChunkRepairAxisDistance(' not in m[1]
    assert expressions==38
    expected=sorted([x['path'] for x in transform['header_changes']]+[x['path'] for x in transform['producer_changes']]+['src/Test/TerrainMeshDirtySeamTest.cpp'])
    actual=subprocess.check_output(['git','diff','--name-only',contract['baseline_head'],'HEAD','--','src','tools','shaders','cmake','CMakeLists.txt'],cwd=R,text=True).splitlines();assert actual==expected
    test=R/'src/Test/TerrainMeshDirtySeamTest.cpp';ref(test);text=test.read_text(encoding='utf-8')
    assert text[text.index('int main()'):].replace('  CheckRepairPolicyDistancePipeline();\n','')==old('src/Test/TerrainMeshDirtySeamTest.cpp')[old('src/Test/TerrainMeshDirtySeamTest.cpp').index('int main()'):]
    for name in ('LitApplyColumnInput','MeshWorkAdmissionInput','FrameStreamingBudgetInput','MemoryBudgetSample','RingReadinessInputs'):assert 'decltype(cutum::'+name+'{}.' in text
    assert 'ShouldMarkMissingOnceOnLitReady(true,true,0,lit.focus_horiz,true,4)' in text and 'IsMissFirstMeshClass(true,5,admission.nearest_miss_horiz)' in text
    mapping=read(R/contract['source_map']);prior_ids=set()
    for name in ('S4_02_M05_BLOCK_BANDS_PROGRESS_2026_12_11.json','S4_02_M05_DIRECT_DISTANCE_PROGRESS_2026_12_11.json'):
        prior_ids.update(read(R/'docs/streaming'/name)['resolved_source_candidates'])
    assert len(prior_ids)==16
    selected=[(i,x) for i,x in enumerate(mapping['numeric_transform_candidates'],1) if i not in prior_ids and x['expression'].startswith('std::abs')];assert len(selected)==38
    negatives=[]
    for name in ('missing-pipeline-count','wrong-pipeline-count','narrow-header','timeout'):
        try:
            if name=='timeout':bad=copy.deepcopy(unit);bad['timeout']=True;outcome(bad,1200)
            elif name=='narrow-header':path='src/World/Streaming/RelightInstallPlanner.h';check_header(path,(R/path).read_text(encoding='utf-8').replace('int64_t focus_horiz','int focus_horiz'))
            elif name=='missing-pipeline-count':domains('terrain_mesh_dirty_seam_test: OK')
            else:domains(domain_output.replace('repair_policy_distance_cases=11','repair_policy_distance_cases=10'))
        except AssertionError:negatives.append(dict(mutation=name,rejected=True))
        else:raise AssertionError('unrejected policy-distance control '+name)
    assert ctx['source_snapshot'](R)==reg['source']
    result=dict(status='PASS_SCOPED_M05_CONNECTED_POLICY_DISTANCE38_AND_CURRENT_RELEASE',contract=reg['contract'],reader=ref(__file__),original_reader=ref(Path(__file__).with_name('n14_m05_arithmetic_verify.py')),summary=ref(B/'summary.json'),source_sha256=reg['source']['sha256'],resolved_source_candidates=[i for i,x in selected],policy_headers=20,wide_declarations=105,source_distance_occurrences=38,wide_pipeline_inputs=11,wide_input_structs=5,original_assertions_preserved=True,original_silent_test_gates=original_test_gates,reader_gate_map=ref(B/'silent-original-test-gate-map.json'),reader_corrections=gate_map['prior_failures'],unit_routes=8,canonical_Release_compilation=True,no_implicit_narrowing_warnings=True,negative_controls=negatives,refs=list(ctx['REFS'].values()),C02_complete=False,M05_complete=False,N14_complete=False,full_S0_S6_complete=False,remaining='Checked neighbor offsets/slice/profile transforms,physical repair ownership/lifecycle/controls/native dependency joins and M05 aggregate. All current graphics/runtime qualification remains scoped to its actual evidence.')
    path=B/'independent-verification.json';assert not path.exists();path.write_text(ctx['json'].dumps(result,indent=2)+'\n',encoding='utf-8');print(result['status'])


if __name__=='__main__':main()
