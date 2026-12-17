"""Complete original C04 property-specific dependency/current-physical aggregate."""
import copy,hashlib,runpy,subprocess
from pathlib import Path
ctx=runpy.run_path(str(Path(__file__).with_name('n14_m05_arithmetic_verify.py')))
R=ctx['R'];D=R/'docs/streaming';B=ctx['B'].with_name('n14-m05-c04-aggregate-r2')
ref,read,verify,linked,outcome=(ctx[k] for k in ('ref','read','verify','linked','outcome'))
baseline_reader=runpy.run_path(str(Path(__file__).with_name('n14_m05_c04_current_baseline_verify.py')))
physical_reader=runpy.run_path(str(Path(__file__).with_name('n14_m05_c04_physical_ingress_verify.py')))

def membership(inventory,reuse,affected,changed):
    expected={(x['index'],x['prefix']) for x in inventory['rows']};assert len(expected)==937
    fresh={(x['index'],x['prefix']) for x in affected['qualified']};assert len(fresh)==356
    kept={(x['index'],x['prefix']) for x in reuse['rows'] if x['disposition'].startswith('REUSE_')};assert len(kept)==534
    measured={(x['selected'],x['prefix']) for x in changed['qualified']};assert len(measured)==47
    assert not fresh&kept and not fresh&measured and not kept&measured and fresh|kept|measured==expected
    return expected,fresh,kept,measured

def main():
    cp=D/'S4_02_M05_C04_AGGREGATE_CONTRACT_2026_12_12.json';c=read(cp);parent=linked(c['parent'])
    assert any(x['id']=='C04' for x in parent['cases'])
    names=['inventory','reuse534','affected356','changed47','new_ingress','new_ingress_calibration','baseline20','current_D03']
    proofs={k:linked(c[k]) for k in names}
    amendment=read(D/'S4_02_M05_C04_AGGREGATE_SOURCE_JOIN_AMENDMENT_2026_12_12.json')
    B.mkdir(exist_ok=False);reconstructed={};allowed=set(proofs['current_D03']['source_projection']['changed'])
    for p in proofs.values():
        assert p['status'].startswith('PASS')
        for x in p.get('refs',[]):
            if ref(x['path'])==x:continue
            rel=Path(x['path']).relative_to(R).as_posix();assert rel in allowed
            old=subprocess.check_output(['git','show',amendment['baseline_commit']+':'+rel],cwd=R)
            matches=[a for a in (old,old.replace(b'\n',b'\r\n')) if len(a)==x['bytes'] and hashlib.sha256(a).hexdigest()==x['sha256']]
            assert matches,x['path'];target=B/'prior-source'/rel;target.parent.mkdir(parents=True,exist_ok=True);target.write_bytes(matches[0])
            reconstructed[x['path']]=dict(original=x,archive=ref(target),D03_changed_path=rel)
    inventory,reuse,affected,changed=(proofs[k] for k in ('inventory','reuse534','affected356','changed47'))
    expected,fresh,kept,measured=membership(inventory,reuse,affected,changed)
    current=ctx['source_snapshot'](R)
    for k in ('reuse534','affected356','new_ingress','current_D03'):assert proofs[k]['source_sha256']==current['sha256']
    calibration=proofs['new_ingress_calibration'];assert calibration['source']==current
    assert len(calibration['membership'])==2 and sum(len(x['cutoffs']) for x in calibration['membership'])==282
    ingress=proofs['new_ingress'];assert ingress['all282_refusals_executed'] and len(ingress['qualified'])==282 and len(ingress['negative_controls'])==7
    assert ingress['partial_admission_observations']['coalesced_before_recovery']>0 and ingress['partial_admission_observations']['publisher_delivery_retained']>0
    assert len(reuse['negative_controls'])==5 and len(affected['negative_controls'])==2
    assert len(calibration['qualified'])==4 and {x['id'] for x in calibration['qualified']}=={'approach','approach-missing','sea','sea-outside'}
    historical=linked(c['old_ingress_counterexamples']);assert len(historical['qualified_counterexamples_preserved'])==2
    for x in historical['qualified_counterexamples_preserved'].values():
        raw=linked(x);assert raw['stage']=='operation_completed' and raw['status']=='FAIL_ACTUAL_BOUNDARY_INGRESS_EFFECT'
    # C03->current exclusive CLI/source projection covers these unchanged
    # direct old fixtures as well;the only production change is inside Tick.
    d03=proofs['current_D03'];assert d03['D03_coverage581_source_bridge']
    assert all(d03['source_projection'][k] for k in ('exact_production_inverse','exclusive_cli','old_selected_fixture_bodies_preserved','other_compile_inputs_unchanged'))
    old=proofs['baseline20'];summary=linked(old['summary']);reg=linked(summary['registration'])
    for source in ('src/Test/MeshDependencyRetirementFixture.h','src/Test/CoordinatorCoverageWriterFixture.h','src/Render/Mesh/ChunkMeshCache.cpp','src/World/Mesh/WorldMeshService.cpp'):
        assert current['files'][source]==reg['source']['files'][source];ref(R/source)
        if source.startswith('src/Test/'):
            text=(R/source).read_text(encoding='utf-8');assert 'TickMeshEmerge(' not in text and 'TickEnter' not in text
    dependency=[];face=None
    for row in summary['rows']:
        if row['id'].startswith('O'):continue
        raw=linked(row['raw']);v=linked(row['outcome']);outcome(v,1200)
        if row['id']=='face-debt-consumer-refusal0':
            assert raw['strict_original_rejection_complete'] and raw['ordinary_refusals']>0 and not raw['bad_alloc_propagated']
            assert raw['debt_refusal']['queue_integrity'] and raw['debt_refusal']['target_queued']
            assert raw['refusal']['data_preserved'] and raw['refusal']['accepted_record_preserved'] and raw['consumer']['complete']
            supplement=changed['baseline_missing_GL_operand_supplement'];assert supplement['outcome']==row['outcome']
            probe=physical_reader['logs'](v,dict(gl=dict(probed=True,version=supplement['operands']['version'],renderer=supplement['operands']['renderer'])))
            face=dict(raw=row['raw'],outcome=row['outcome'],GL=probe,disposition='REUSE_EXACT_UNCHANGED_C03_CURRENT_DIRECT_CONSUMER')
        else:
            baseline_reader['dependency'](raw,raw['case'],raw['prefix'])
            dependency.append(dict(raw=row['raw'],outcome=row['outcome'],disposition='REUSE_EXACT_UNCHANGED_C03_CURRENT_DIRECT_CONSUMER'))
    assert len(dependency)==6 and face
    price=linked(c['price']);assert price['C03_complete'] and price['record_payload_bytes']==240 and price['record_node_bytes']==price['record_sentinel_bytes']==304
    assert price['fixed_record_source_bytes']==344 and price['coordinator_inline_bytes']==696
    current_summary=linked(d03['summary']);ctx['validate_record'](linked(current_summary['provenance']),current,verify(current_summary['canonical_executable']))
    ctx['validate_record'](linked(current_summary['provenance']),current,R/'bin/Cubatarium.exe')
    controls=[]
    bad=copy.deepcopy(reuse);bad['rows']=[x for x in bad['rows'] if (x['index'],x['prefix'])!=next(iter(kept))]
    try:membership(inventory,bad,affected,changed)
    except AssertionError:controls.append(dict(mutation='missing-original-cutoff',rejected=True))
    else:raise AssertionError('missing cutoff accepted')
    assert ctx['source_snapshot'](R)==current
    result=dict(status='PASS_M05_C04_PREACCEPTANCE_REQUIRES_COMMITTED_WITNESS',contract=ref(cp),reader=ref(__file__),source_sha256=current['sha256'],original937_positions=937,current_affected_positions=356,reused_unchanged_positions=534,prior_changed_positions_current_join=47,new_ingress_refusal_positions=282,new_ingress_controls=4,dependency_queue_controls=dependency,face_debt_consumer_control=face,negative_controls=controls,historical_source_reconstructions=list(reconstructed.values()),proofs={k:c[k] for k in names},refs=list(ctx['REFS'].values()),all_C04_gates_pass=True,C04_pass_candidate=True,C04_complete=False,M05_complete=False,N14_complete=False,A05_complete=False,full_S0_S6_complete=False)
    (B/'verification.json').write_text(ctx['json'].dumps(result,indent=2)+'\n',encoding='utf-8');print(result['status'])
if __name__=='__main__':main()
