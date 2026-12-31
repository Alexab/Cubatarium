"""Exact C03 source projection and current thirteen coverage effects;D03 only."""
import copy,runpy,subprocess
from pathlib import Path
base=runpy.run_path(str(Path(__file__).with_name('n14_m05_c04_current_baseline_verify.py')))
physical=runpy.run_path(str(Path(__file__).with_name('n14_m05_c04_physical_ingress_verify.py')))
ctx=base['ctx'];R=ctx['R'];B=ctx['B'].with_name('n14-m05-c04-current-dependency-r1')
ref,read,verify,linked,outcome=(ctx[k] for k in ('ref','read','verify','linked','outcome'))

def source_projection(contract,reg):
    prior=linked(contract['prior_baseline']);oldreg=linked(prior['registration'])
    source='src/World/Streaming/ChunkEmergeCoordinator.cpp'
    header='src/Test/Native/CoordinatorCoverageWriterCases.h';cli='src/Test/WorldOwnedStorageTest.cpp';added='src/Test/BoundaryRepairPhysicalIngressFixture.h'
    changed={p for p in set(oldreg['source']['files'])|set(reg['source']['files']) if oldreg['source']['files'].get(p)!=reg['source']['files'].get(p)}
    assert changed=={source,header,cli,added}
    contents={p:(R/p).read_text(encoding='utf-8') for p in changed}
    def old(p):return subprocess.check_output(['git','show',contract['prior_commit']+':'+p],cwd=R).decode('utf-8').replace('\r\n','\n')
    face=("              // d points from this target to its neighbor, so inspect the\n"
          "              // target's face in d rather than the neighbor's opposite face.\n"
          "              const int face = ChunkMeshFaceIndexForDelta(d);")
    assert contents[source].count(face)==1
    assert contents[source].replace(face,'              const int face = SeaSeamPeerFaceTowardPublisher(d.x, d.z);')==old(source)
    assert contents[header].replace('  static Json RunBoundaryIngress(const std::string &kind,int prefix);\n','')==old(header)
    entry='    if(argc==5&&std::string(argv[1])=="--boundary-repair-physical-ingress")\n'
    end='    if(argc==3&&std::string(argv[1])=="--boundary-repair-owner-pricing")\n'
    text=contents[cli];start=text.index(entry);stop=text.index(end,start)
    assert (text[:start]+text[stop:]).replace('#include "Test/BoundaryRepairPhysicalIngressFixture.h"\n','')==old(cli)
    assert contents[cli].count('CoordinatorCoverageWriterProbe::RunBoundaryIngress(')==1
    assert 'inline thread_local Witness *Active=nullptr;' in contents[added]
    assert contents[added].count('observation::BeforeAttempt=&Read;')==1
    assert contents[added].index('boundary_ingress_observation::Scope read_only(witness);')>contents[added].index('CoordinatorCoverageWriterProbe::RunBoundaryIngress(')
    closure=['src/Test/CoordinatorCoverageWriterFixture.h','src/Test/CoordinatorPhysicalWriterFixture.h','src/Test/Native/CoordinatorPhysicalWriterCases.h','src/Test/Native/ColumnRecordWriterCases.h',header]
    for p in closure:
        text=contents[p] if p in contents else (R/p).read_text(encoding='utf-8');ref(R/p)
        for forbidden in ('TickMeshEmerge(','TickEnterGateMeshDrain(','TickEnterStreamingWarmup(','UpdateStreaming(','TickStreaming('):assert forbidden not in text
    for p in changed:ref(R/p)
    return dict(changed=sorted(changed),exact_production_inverse=True,exclusive_cli=True,old_selected_fixture_bodies_preserved=True,coverage_direct_consumers_exclude_changed_tick=True,other_compile_inputs_unchanged=True)

def main():
    summary=read(B/'summary.json');reg=linked(summary['registration']);c=linked(reg['contract']);verify(reg['driver']);verify(reg['executable'])
    assert ctx['source_snapshot'](R)==reg['source'];projection=source_projection(c,reg)
    q=linked(c['current_calibration']);assert q['source']==reg['source']
    inventory=linked(c['cutoff_inventory']);assert (inventory['total'],inventory['remaining_original_cutoff_dispositions'])==(937,890)
    prior=linked(c['prior_baseline']);old={int(Path(x['raw']['path']).parent.name[1:])-1:x for x in prior['rows'] if Path(x['raw']['path']).parent.name.startswith('O')}
    assert [x['index'] for x in summary['rows']]==list(range(38,51));qualified=[];raws=[]
    for row in summary['rows']:
        i=row['index'];raw=linked(row['raw']);v=linked(row['outcome']);outcome(v,1200)
        assert v['command']==[reg['executable']['path'],'--column-coordinator-coverage-writer',str(i),'-1',row['raw']['path']]
        base['coverage'](raw,i);gl=physical['logs'](v,raw);oldraw=linked(row['prior']);assert row['prior']==old[i]['raw']
        for key in ('before','first','after','consumer','frame_between','operation_steps','hot_birth_preserved','record_node_requests','request_sizes'):assert raw.get(key)==oldraw.get(key),key
        qualified.append(dict(index=i,raw=row['raw'],outcome=row['outcome'],GL=gl,semantic_and_request_array_equal=True));raws.append(raw)
    outcome(linked(summary['canonical_build']),2400)
    ctx['validate_record'](linked(summary['provenance']),reg['source'],verify(summary['canonical_executable']))
    ctx['validate_record'](linked(summary['provenance']),reg['source'],R/'bin/Cubatarium.exe')
    controls=[]
    for mutation in ('lost-current-successor','lost-data','changed-array'):
        bad=copy.deepcopy(raws[2])
        try:
            if mutation=='lost-current-successor':bad['consumer']['actual_current_successor']=False
            elif mutation=='lost-data':bad['after']['data_preserved']=False
            else:bad['request_sizes'][0]+=1
            base['coverage'](bad,40)
            assert bad['request_sizes']==raws[2]['request_sizes']
        except AssertionError:controls.append(dict(mutation=mutation,rejected=True))
        else:raise AssertionError('unrejected dependency bridge control '+mutation)
    assert ctx['source_snapshot'](R)==reg['source']
    result=dict(status='PASS_SCOPED_D03_C03_CURRENT_COVERAGE13_SOURCE_AND_CANONICAL',contract=reg['contract'],reader=ref(__file__),source_sha256=reg['source']['sha256'],summary=ref(B/'summary.json'),source_projection=projection,qualified=qualified,negative_controls=controls,refs=list(ctx['REFS'].values()),D03_coverage581_source_bridge=True,D01_numeric_equivalence_complete=False,D02_refusal_bisimulation_complete=False,other356_D03_complete=False,remaining_original_cutoff_dispositions=890,C04_complete=False,M05_complete=False,N14_complete=False,full_S0_S6_complete=False)
    p=B/'independent-verification.json';assert not p.exists();p.write_text(ctx['json'].dumps(result,indent=2)+'\n',encoding='utf-8');print(result['status'])
if __name__=='__main__':main()
