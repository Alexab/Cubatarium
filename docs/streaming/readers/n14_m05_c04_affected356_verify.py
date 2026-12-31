"""Independent selected356 current source/allocator/consumer/own-context join."""
import copy,re,runpy
from pathlib import Path
ctx=runpy.run_path(str(Path(__file__).with_name('n14_m05_arithmetic_verify.py')))
R=ctx['R'];B=ctx['B'].with_name('n14-m05-c04-affected356-r1')
callback=runpy.run_path(str(Path(__file__).with_name('b05_callback120_resume.py')))
physical=runpy.run_path(str(R/'tools/b05_current_refusal_check.py'))
ref,read,verify,linked,outcome=(ctx[k] for k in ('ref','read','verify','linked','outcome'))

def gl(v,raw):
    text='\n'.join(verify(v[k]).read_text(encoding='utf-8-sig') for k in ('stdout','stderr'))
    probes=re.findall(r'\[RenderBackendCaps\] probe version="([^"]+)" renderer="([^"]+)" compute=([01]) ssbo=([01]) mdi=([01])',text)
    assert len(probes)==1
    g=raw.get('actual_gl',raw.get('gl'));assert g and g['renderer']==probes[0][1]
    if 'version' in g:assert g['version']==probes[0][0]
    if 'major' in g:
        assert g['query_error']==0 and g['major']>=3
        assert probes[0][0].startswith(str(g['major'])+'.'+str(g['minor'])+'.')
    if 'probed' in g:assert g['probed']
    return dict(version=probes[0][0],renderer=g['renderer'],same_process=True,raw=g)

def refusal(case,prefix,raw,v):
    if case['family']=='callback':callback['assess'](case['current_spec'],prefix,raw,v)
    else:assert all(physical['assess'](case['current_spec'],prefix,raw,v['exit_code'],v['timeout']).values())

def main():
    summary=read(B/'summary.json');assert summary['status']=='PASS_EXECUTED_AFFECTED356_REQUIRES_INDEPENDENT_JOIN' and summary['frozen']
    reg=linked(summary['registration']);c=linked(reg['contract']);verify(reg['driver']);verify(reg['executable']);s=ctx['source_snapshot'](R);assert s==reg['source']
    inventory=linked(c['inventory']);q=linked(c['current_calibration']);assert q['source']==s
    sourceproof=linked(c['current_source_proof']);assert sourceproof['source_sha256']==s['sha256']
    for x in c['affected_source_dependencies']:verify(x)
    calibration=read(B/'calibration.json');cases={x['spec']['index']:x for x in calibration['cases']};assert len(cases)==38
    old={x['spec']['index']:x for x in reg['cases']};deltas=[];positive_refs=[];raws=[]
    for row in summary['positives']:
        case=cases[row['index']];assert row['passed'] and row['prefix']==-1
        raw=linked(row['raw']);v=linked(row['outcome']);outcome(v,1200)
        assert v['command'][-3:]==[str(row['index']),'-1',row['raw']['path']]
        assert v['command'][0]==reg['executable']['path'];g=gl(v,raw)
        old_sizes=old[row['index']]['spec']['current_request_sizes'] if row['family']=='callback' else old[row['index']]['spec']['request_sizes']
        sizes=raw['request_sizes'];assert len(old_sizes)==len(sizes)
        for n,(a,b) in enumerate(zip(old_sizes,sizes)):
            if a!=b:assert (a,b)==(24,32);deltas.append(dict(index=row['index'],prefix=n,old_bytes=a,current_bytes=b))
        assert case['current_spec']['current_request_sizes']==case['current_spec']['request_sizes']==sizes
        if row['family']=='callback':
            adapted=copy.deepcopy(case['current_spec']);adapted['original_request_sizes']=sizes;callback['positive'](adapted,raw,v)
        else:assert raw['consumer']['complete'] and raw['status'].startswith('PASS') and 'exception' not in raw and raw['physical_seconds']<=10
        positive_refs.append(dict(index=row['index'],raw=row['raw'],outcome=row['outcome'],GL=g))
    expected={(x['index'],x['prefix']) for x in inventory['rows'] if x['index']<38};assert len(expected)==356
    assert len(summary['rows'])==356;seen=set();qualified=[]
    for row in summary['rows']:
        key=row['index'],row['prefix'];assert key in expected and key not in seen and row['passed'];seen.add(key)
        case=cases[key[0]];raw=linked(row['raw']);v=linked(row['outcome']);outcome(v,1200)
        assert v['command'][0]==reg['executable']['path'] and v['command'][-3:]==[str(key[0]),str(key[1]),row['raw']['path']]
        refusal(case,key[1],raw,v);g=gl(v,raw)
        qualified.append(dict(index=key[0],prefix=key[1],raw=row['raw'],outcome=row['outcome'],GL=g,disposition='REVALIDATE_AFFECTED_CURRENT_PASS'));raws.append((case,key[1],raw,v))
    assert seen==expected;controls=[]
    for family in ('callback','physical'):
        case,prefix,raw,v=copy.deepcopy(next(x for x in raws if x[0]['family']==family))
        if family=='callback':raw['semantic_source_before_node']=False
        else:raw['ordinary_refusals']=0
        try:refusal(case,prefix,raw,v)
        except AssertionError:controls.append(dict(family=family,missing_source_or_refusal_rejected=True))
        else:raise AssertionError('unrejected affected refusal control')
    assert ctx['source_snapshot'](R)==s
    result=dict(status='PASS_SCOPED_C04_AFFECTED356_ORIGINAL_CURRENT_REFUSALS',registration=ref(B/'registration.json'),reader=ref(__file__),source_sha256=s['sha256'],summary=ref(B/'summary.json'),positives=positive_refs,qualified=qualified,allocation_byte_deltas=deltas,negative_controls=controls,refs=list(ctx['REFS'].values()),original356_dispositions_complete=True,remaining_original_cutoff_dispositions=534,C04_complete=False,M05_complete=False,N14_complete=False,full_S0_S6_complete=False)
    p=B/'independent-verification.json';assert not p.exists();p.write_text(ctx['json'].dumps(result,indent=2)+'\n',encoding='utf-8');print(result['status'])
if __name__=='__main__':main()
