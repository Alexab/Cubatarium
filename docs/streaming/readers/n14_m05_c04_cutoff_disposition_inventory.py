"""Exact937 historical cutoff rows and open property-specific reuse obligations."""
import copy,runpy
from pathlib import Path
ctx=runpy.run_path(str(Path(__file__).with_name('n14_m05_arithmetic_verify.py')))
R=ctx['R'];D=R/'docs/streaming';B=ctx['B'].with_name('n14-m05-c04-cutoff-disposition-inventory-r1')
ref,read,verify,linked=(ctx[k] for k in ('ref','read','verify','linked'))
callback=runpy.run_path(str(Path(__file__).with_name('b05_callback120_resume.py')))
physical=runpy.run_path(str(R/'tools/b05_current_refusal_check.py'))

def main():
    c=read(D/'S4_02_M05_C04_CUTOFF_DISPOSITION_CONTRACT_2026_12_12.json');linked(c['original_acceptance'])
    cs=linked(c['callback_summary']);ps=linked(c['physical_summary'])
    cm={x['index']:x for x in linked(c['callback_membership'])['rows']}
    pm={x['index']:x for x in linked(c['physical_membership'])['cases']}
    operations={x['id']:x for x in linked(c['operations'])['cases']}
    changed=linked(c['changed47']);proof=linked(changed['verification'])
    actual47={(x['selected'],x['prefix']):x for x in proof['qualified']};assert len(actual47)==47
    expected={(i,p) for i,x in cm.items() for p in x['all_current_cutoffs']}|{(i,p) for i,x in pm.items() for p in x['cutoffs']}
    assert len(expected)==937
    rows=[];seen=set();old_records=[]
    for family,summary in [('callback',cs),('physical',ps)]:
        for row in summary['rows']:
            i=row['index'] if family=='callback' else pm[next(x for x in pm if pm[x]['id']==row['id'])]['index']
            key=i,row['prefix'];assert key in expected and key not in seen;seen.add(key)
            raw=linked(row['raw']);o=linked(row['outcome'])
            for k in ('stdout','stderr'):verify(o[k])
            assert o['exit_code']==0
            if row.get('outcome_schema')=='fixed-focus-manual-v1':o=callback['focus_outcome'](o)
            else:assert not o['timeout']
            if family=='callback':callback['assess'](cm[i],key[1],raw,o)
            else:assert all(physical['assess'](pm[i],key[1],raw,o['exit_code'],o['timeout']).values())
            op=operations[row['id']];fresh=actual47.get(key)
            if fresh:linked(fresh['raw']);linked(fresh['outcome'])
            disposition='REVALIDATED_AT_PINNED_SOURCE_CURRENT_DEPENDENCY_JOIN_OPEN' if fresh else 'REUSE_CANDIDATE_DEPENDENCY_PROOF_OPEN'
            required=['D03'] if fresh else ['D01','D02','D03'] if i>=38 else ['D01','D03']
            rows.append(dict(id=row['id']+'-prefix'+str(key[1]),operation=row['id'],index=i,prefix=key[1],family=family,profile=op.get('profile'),regime=op.get('regime'),producer_rows=op['rows'],operation_spec=op,historical_raw=row['raw'],historical_outcome=row['outcome'],current_changed_position=fresh,disposition=disposition,required_dependency_proofs=required,current_dependency_disposition_accepted=False))
            old_records.append((family,cm.get(i) if family=='callback' else pm[i],key[1],raw,o))
    assert seen==expected and sum(x['current_changed_position'] is None for x in rows)==890
    assert sum(x['index']>=38 and x['current_changed_position'] is None for x in rows)==534
    assert sum(x['index']<38 for x in rows)==356
    controls=[]
    for family,spec,prefix,raw,o in (old_records[0],next(x for x in old_records if x[0]=='physical')):
        bad=copy.deepcopy(raw)
        try:
            if family=='callback':
                bad['semantic_source_before_node']=False;callback['assess'](spec,prefix,bad,o)
            else:
                bad['ordinary_refusals']=0;assert all(physical['assess'](spec,prefix,bad,o['exit_code'],o['timeout']).values())
        except AssertionError:controls.append(dict(family=family,rejected=True))
        else:raise AssertionError('unrejected original raw control '+family)
    result=dict(status='PASS_EXACT937_INVENTORY_WITH890_REUSE_DEPENDENCIES_OPEN',contract=ref(D/'S4_02_M05_C04_CUTOFF_DISPOSITION_CONTRACT_2026_12_12.json'),reader=ref(__file__),rows=rows,total=937,revalidated_changed_at_pinned_source=47,unchanged_coverage_dependency_rows=534,other_callback_physical_pipeline_rows=356,remaining_original_cutoff_dispositions=890,negative_controls=controls,refs=list(ctx['REFS'].values()),all890_dispositions_accepted=False,C04_complete=False,M05_complete=False,N14_complete=False,full_S0_S6_complete=False)
    B.mkdir(exist_ok=False);(B/'inventory.json').write_text(ctx['json'].dumps(result,indent=2)+'\n',encoding='utf-8');print(result['status'])
if __name__=='__main__':main()
