"""All47 changed real callback request cutoffs and same-process GL operands."""
import copy,re,runpy
from pathlib import Path
ctx=runpy.run_path(str(Path(__file__).with_name('n14_m05_arithmetic_verify.py')))
R=ctx['R'];D=R/'docs/streaming';B=ctx['B'].with_name('n14-m05-c04-changed-node-refusals-r1')
checks=runpy.run_path(str(R/'tools/b05_current_refusal_check.py'))
ref,read,verify,linked,outcome=(ctx[k] for k in ('ref','read','verify','linked','outcome'))
def probe(v):
    text='\n'.join(verify(v[k]).read_text(encoding='utf-8-sig',errors='strict') for k in ('stdout','stderr'))
    matches=re.findall(r'\[RenderBackendCaps\] probe version="([^"]+)" renderer="([^"]+)" compute=([01]) ssbo=([01]) mdi=([01])',text)
    assert len(matches)==1,'missing or ambiguous same-process probe'
    version,renderer,compute,ssbo,mdi=matches[0]
    assert version and renderer
    return dict(version=version,renderer=renderer,compute=int(compute),ssbo=int(ssbo),mdi=int(mdi),source='same-process stdout/stderr actual glGetString/extension probe',GPU_dispatch_proved=False,numerical_GL_limits_proved=False)
def refusal(spec,positive,raw,v):
    case=dict(index=spec['selected'],request_sizes=positive['request_sizes'])
    gates=checks['assess'](case,spec['prefix'],raw,v['exit_code'],v['timeout']);assert all(gates.values()),gates
    assert raw['ordinary_refusals']>0 and raw['refusal_operation']['data_preserved'] and raw['refusal_operation']['accepted_record_preserved']
    before,owner=raw['before_owner'],raw['refusal_owner']
    assert owner['accepted_work_owned'] and owner['world_epoch']==before['world_epoch'] and owner['incarnation']==before['incarnation']
    if spec['selected'] in (47,48):assert raw['second_owner']['accepted_work_owned'] and raw['recovery_source_before_node']
    else:assert raw['accepted_before_retry'] and raw['hot_birth_preserved']
    assert 0<raw['physical_seconds']<=10
    return gates

def main():
    summary=read(B/'summary.json');reg=linked(summary['registration']);c=linked(reg['contract']);assert ctx['source_snapshot'](R)==reg['source']
    verify(reg['driver']);verify(reg['executable']);prior=linked(reg['prior_registration']);assert prior['source']==reg['source']
    ctx['validate_record'](linked(reg['canonical_provenance']),reg['source'],R/'bin/Cubatarium.exe')
    baseline=linked(c['baseline_verification']);b_receipt=linked(c['baseline_receipt']);assert b_receipt['verification']==c['baseline_verification']
    for item in baseline['refs']:verify(item)
    membership=linked(c['original_membership']);old={x['id']:x for x in membership['cases']};assert sum(len(x['cutoffs']) for x in old.values())==817
    expected={(x['selected'],x['prefix']) for x in baseline['changed_allocation_positions']};assert len(expected)==47
    log_contract=read(D/'S4_02_M05_C04_GL_LOG_JOIN_CONTRACT_2026_12_11.json')
    for k in ('probe_source','context_source','cli_source'):verify(log_contract[k])
    emitter=Path(log_contract['probe_source']['path']).read_text(encoding='utf-8')
    for value in ('glGetString(GL_VERSION)','glGetString(GL_RENDERER)','glewIsExtensionSupported(name) == GL_TRUE','caps.ProbeCompleted = true;','[RenderBackendCaps] probe version='):assert value in emitter
    assert len(c['rows'])==len(summary['rows'])==47;seen=set();qualified=[];raws=[]
    for spec,row in zip(c['rows'],summary['rows']):
        assert spec['id']==row['id'] and row['passed'];key=spec['selected'],spec['prefix'];assert key in expected and key not in seen;seen.add(key)
        original=old[spec['case_id']];assert original['index']==spec['selected'] and spec['prefix'] in original['cutoffs']
        positive=linked(spec['current_positive']);assert positive['selected_case']==spec['selected'] and positive['selected_prefix']==-1
        assert len(positive['request_sizes'])==len(original['request_sizes'])
        assert original['request_sizes'][spec['prefix']]==24 and positive['request_sizes'][spec['prefix']]==32
        v=linked(row['outcome']);outcome(v,1200)
        assert v['command']==[reg['executable']['path'],spec['selector'],*spec['arguments'],row['raw']['path']]
        raw=linked(row['raw']);gates=refusal(spec,positive,raw,v);gl=probe(v)
        if 'gl' in raw:assert raw['gl']['probed'] and raw['gl']['version']==gl['version'] and raw['gl']['renderer']==gl['renderer']
        qualified.append(dict(id=spec['id'],selected=spec['selected'],prefix=spec['prefix'],gates=gates,GL_operands=gl,raw=row['raw'],outcome=row['outcome']))
        raws.append((spec,positive,raw,v))
    assert seen==expected
    # Supplement the earlier ownership-only control with its own archived
    # probe,not another process's GL identity. Its old raw annotation stays.
    extra=linked(log_contract['baseline_missing_operand_outcome']);outcome(extra,1200)
    missing_gl_supplement=probe(extra)
    negatives=[]
    spec,pos,raw,v=raws[0]
    for name in ('no-real-refusal','lost-data','wrong-prefix-width','foreign-owner','failed-consumer','missing-gl-probe'):
        bad=copy.deepcopy(raw)
        try:
            if name=='missing-gl-probe':
                fake=copy.deepcopy(v);fake['stderr']=fake['stdout'];probe(fake)
            else:
                if name=='no-real-refusal':bad['ordinary_refusals']=0
                elif name=='lost-data':bad['refusal_operation']['data_preserved']=False
                elif name=='wrong-prefix-width':bad['request_sizes'][spec['prefix']]=24
                elif name=='foreign-owner':bad['refusal_owner']['world_epoch']+=1
                else:bad['consumer']['complete']=False
                refusal(spec,pos,bad,v)
        except AssertionError:negatives.append(dict(mutation=name,rejected=True))
        else:raise AssertionError('unrejected C04 refusal control '+name)
    assert ctx['source_snapshot'](R)==reg['source']
    result=dict(status='PASS_SCOPED_C04_ALL47_CHANGED_CALLBACK_REFUSALS_AND_GL_LOG_JOIN',contract=reg['contract'],GL_log_join_contract=ref(D/'S4_02_M05_C04_GL_LOG_JOIN_CONTRACT_2026_12_11.json'),reader=ref(__file__),summary=ref(B/'summary.json'),source_sha256=reg['source']['sha256'],current_refusal_processes=47,original_membership_preserved=True,qualified=qualified,baseline_missing_GL_operand_supplement=dict(outcome=log_contract['baseline_missing_operand_outcome'],operands=missing_gl_supplement),negative_controls=negatives,refs=list(ctx['REFS'].values()),unchanged_original_refusal_dispositions_complete=False,approach_ingress_execution=False,sea_band_ingress_execution=False,GPU_dispatch_proved=False,native_game_matrix_proved=False,C04_complete=False,M05_complete=False,N14_complete=False,full_S0_S6_complete=False,next_action='Exact unchanged original cutoff/source dispositions and actual approach/sea-band coalescing ingress execution,remaining partial-admission/current-successor C04 joins,then aggregate. C05-C08 and full S0-S6 remain OPEN.')
    p=B/'independent-verification.json';assert not p.exists();p.write_text(ctx['json'].dumps(result,indent=2)+'\n',encoding='utf-8');print(result['status'])
if __name__=='__main__':main()
