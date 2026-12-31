"""Current callback/queue batch,without whole C04 or absent backend attribution."""
import copy
from pathlib import Path
import runpy
ctx=runpy.run_path(str(Path(__file__).with_name('n14_m05_arithmetic_verify.py')))
R=ctx['R'];D=R/'docs/streaming';B=ctx['B'].with_name('n14-m05-c04-current-baseline-r1')
ref,read,verify,linked,outcome=(ctx[k] for k in ('ref','read','verify','linked','outcome'))
def gl(v):assert v['probed'] and v['renderer'] and v['version']
def coverage(v,index):
    assert v['selected_case']==index and v['selected_prefix']==-1 and v['profile']=='flat'
    assert v['status'].startswith('PASS') and 'exception' not in v and 0<v['physical_seconds']<=10
    assert v['consumer']['complete'] and v['hot_birth_preserved'] and v['record_node_requests']==0
    assert v['after']['data_preserved'] and v['after']['accepted_record_preserved'];gl(v['gl'])
    assert len(v['request_sizes'])==v['attempts'] and all(x>0 for x in v['request_sizes'])
    if index in (38,39,40):assert v['regime']==index-38
    if index==40:assert v['before']['other_y_mask']==63 and v['consumer']['independent_other_y_preserved']
    if index in (47,48):assert v['frame_between'] is (index==48)
    if index in (45,46):assert v['consumer']['expected_unresolved_gate'] and v['consumer']['actual_recovery_complete'] is False
    elif index!=38:assert v['consumer']['actual_current_successor']
def dependency(v,kind,prefix):
    assert v['case']==kind and v['prefix']==prefix and v['status'].startswith('PASS') and 'exception' not in v
    assert v['after']['data_preserved'] and v['after']['predecessor_preserved']
    assert v['retry']['data_preserved'] and v['retry']['backlog']==0;gl(v['gl'])
    if prefix==0:assert v['ordinary_refusals']>0 and v['attempts']>=1
    if kind=='stale':assert v['actual_current_successor'] and (v['retry']['executable_owner'] or v['retry']['all_current'])
    else:assert v['retry']['predecessor_preserved'] and v['retry']['mesh_revisions_unchanged'] and not v['retry']['executable_owner']
    if kind=='batch' and prefix==-1:assert v['after']['backlog']==17
    if kind=='current' and prefix==-1:assert v['after']['backlog']==0

def main():
    summary=read(B/'summary.json');reg=linked(summary['registration']);c=linked(reg['contract']);assert ctx['source_snapshot'](R)==reg['source']
    verify(reg['driver']);verify(reg['executable']);prior=linked(reg['prior_registration']);assert prior['source']==reg['source']
    ctx['validate_record'](linked(reg['canonical_provenance']),reg['source'],R/'bin/Cubatarium.exe')
    assert len(summary['rows'])==len(c['rows'])==20
    changes=[];states=[];raws={};caps=[]
    for spec,row in zip(c['rows'],summary['rows']):
        assert spec['id']==row['id'] and row['passed'];v=linked(row['outcome']);outcome(v,1200)
        assert v['command']==[reg['executable']['path'],spec['selector'],*spec['arguments'],row['raw']['path']]
        raw=linked(row['raw']);assert raw['status'].startswith('PASS') and 'exception' not in raw;raws[row['id']]=raw
        if spec['selector']=='--column-coordinator-coverage-writer':
            index=int(spec['arguments'][0]);coverage(raw,index);old=linked(spec['prior_positive']);coverage(old,index)
            before=old['request_sizes'];after=raw['request_sizes'];assert len(before)==len(after)
            for i,(a,b) in enumerate(zip(before,after)):
                if a!=b:
                    assert (a,b)==(24,32)
                    changes.append(dict(id=spec['id'],selected=index,prefix=i,old_bytes=a,current_bytes=b))
            compared=['before','first','after','consumer','frame_between','operation_steps','hot_birth_preserved','record_node_requests']
            assert all(old.get(k)==raw.get(k) for k in compared)
            states.append(dict(id=spec['id'],prior=spec['prior_positive'],current=row['raw'],requests=len(after),exact_semantic_fields=compared))
        elif spec['selector']=='--mesh-dependency-retirement':dependency(raw,*[spec['arguments'][0],int(spec['arguments'][1])])
        else:
            assert spec['id']=='face-debt-consumer-refusal0' and spec['gl_operands_expected'] is False
            assert raw['strict_original_rejection_complete'] and raw['ordinary_refusals']>0 and not raw['bad_alloc_propagated']
            assert raw['debt_refusal']['queue_integrity'] and raw['debt_refusal']['target_queued']
            assert raw['refusal']['data_preserved'] and raw['refusal']['accepted_record_preserved']
            assert raw['consumer']['complete'] and raw['consumer']['source_before_node'] and raw['consumer']['accepted_data_after_maintenance']
            assert 0<raw['physical_seconds']<=10 and 'gl' not in raw
        if spec.get('gl_operands_expected',True):gl(raw['gl']);caps.append(dict(id=spec['id'],operands=raw['gl']))
    assert len(states)==13 and len(caps)==19 and len(changes)==47
    negatives=[]
    for name in ('missing-current-successor','foreign-gl','lost-data','no-real-refusal','broken-queue-retirement'):
        try:
            if name in ('missing-current-successor','foreign-gl','lost-data'):
                bad=copy.deepcopy(raws['O40'])
                if name=='missing-current-successor':bad['consumer']['actual_current_successor']=False
                elif name=='foreign-gl':bad['gl']['probed']=False
                else:bad['after']['data_preserved']=False
                coverage(bad,39)
            else:
                bad=copy.deepcopy(raws['dependency-stale-refusal0'])
                if name=='no-real-refusal':bad['ordinary_refusals']=0
                else:bad['retry']['backlog']=1
                dependency(bad,'stale',0)
        except AssertionError:negatives.append(dict(mutation=name,rejected=True))
        else:raise AssertionError('unrejected C04 baseline control '+name)
    assert ctx['source_snapshot'](R)==reg['source']
    result=dict(status='PASS_SCOPED_C04_CURRENT20_AND_REQUEST_DELTA47_NOT_FULL_C04',contract=reg['contract'],reader=ref(__file__),summary=ref(B/'summary.json'),source_sha256=reg['source']['sha256'],current_processes=20,current_coverage_positives=13,dependency_routes=6,face_debt_first_refusal_routes=1,actual_GL_operand_rows=caps,GL_operands_INCOMPLETE_rows=['face-debt-consumer-refusal0'],coverage_semantics_unchanged=states,changed_allocation_positions=changes,all_original_refusal_dispositions_complete=False,approach_ingress_execution=False,sea_band_ingress_execution=False,negative_controls=negatives,refs=list(ctx['REFS'].values()),C04_complete=False,M05_complete=False,N14_complete=False,full_S0_S6_complete=False,next_action='Register and execute47 changed actual-callback allocation positions;unchanged original cutoff source/dependency mapping,approach and sea-band real ingress cases and remaining partial-admission/current-successor C04 joins stay OPEN.')
    p=B/'independent-verification.json';assert not p.exists();p.write_text(ctx['json'].dumps(result,indent=2)+'\n',encoding='utf-8');print(result['status'])
if __name__=='__main__':main()
