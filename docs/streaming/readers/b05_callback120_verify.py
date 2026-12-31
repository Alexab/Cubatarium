"""Independent exact membership/raw/source join of callback108+12."""
import copy
import json
from pathlib import Path
import runpy

ctx=runpy.run_path(str(Path(__file__).with_name('b05_callback120_resume.py')))
R,D,H,B=[ctx[k] for k in ('R','D','H','B')]
read,write,ref,verify,assess,positive,source_snapshot=[ctx[k] for k in ('read','write','ref','verify','assess','positive','source_snapshot')]


def main():
    summary=read(B/'summary.json');assert summary['status']=='PASS_CURRENT_CALLBACK120_ORIGINAL108_AND_ADDITIONAL12' and summary['frozen']
    reg=read(verify(summary['registration']))
    for k in ('driver','assessor','prior_registration','reused_positive_summary','executable'):verify(reg[k])
    prior=read(reg['prior_registration']['path']);contract=read(verify(prior['contract']))
    assert reg['source']==prior['source']==source_snapshot(R)
    build=read(verify(prior['build']));verify(build['executable'])
    assert build['source']==reg['source'] and build['executable']['sha256']==reg['executable']['sha256']
    specs={x['index']:x for x in contract['rows']}
    expected={(s['index'],p) for s in specs.values() for p in s['all_current_cutoffs']}
    original={(s['index'],p) for s in specs.values() for p in s['original_cutoffs']}
    additional={(s['index'],p) for s in specs.values() for p in s['additional_cutoffs']}
    assert len(expected)==120 and len(original)==108 and len(additional)==12
    assert not original&additional and original|additional==expected
    pos=read(verify(summary['positive_summary']));assert len(pos['rows'])==31
    for row in pos['rows']:
        o=read(verify(row['outcome']));v=read(verify(row['raw']))
        for key in ('stdout','stderr'):verify(o[key])
        positive(specs[row['index']],v,o)
    seen=set();negatives=[]
    for row in summary['rows']:
        key=row['index'],row['prefix'];assert key in expected and key not in seen;seen.add(key)
        assert row['status']=='PASS' and row['original']==(key in original)
        o=read(verify(row['outcome']));v=read(verify(row['raw']))
        for name in ('stdout','stderr'):verify(o[name])
        if row.get('outcome_schema')=='fixed-focus-manual-v1':
            assert key==(0,0)
            o=ctx['focus_outcome'](o)
        else:assert 'timeout' in o
        assert o['exit_code']==0 and not o['timeout'] and o['seconds']<30
        assert o['command'][1:4]==[specs[key[0]]['option'],str(key[0]),str(key[1])]
        assert row['raw']['path']==o['command'][4]
        assess(specs[key[0]],key[1],v,o)
        assert v['attempt_request_sizes'][:key[1]+1]==specs[key[0]]['current_request_sizes'][:key[1]+1]
        if key in ((0,0),(10,5),(11,10)):
            for field in ('data_preserved','semantic_source_before_node'):
                bad=copy.deepcopy(v);bad[field]=False
                try:assess(specs[key[0]],key[1],bad,o)
                except AssertionError:negatives.append(dict(index=key[0],prefix=key[1],field=field,rejected=True))
                else:raise AssertionError('reader accepted altered '+field)
    assert seen==expected
    assert source_snapshot(R)==reg['source']
    result=dict(status='PASS_INDEPENDENT_CALLBACK120_ORIGINAL108_ADDITIONAL12_CURRENT_PHYSICAL_RECOVERY',
                summary=ref(B/'summary.json'),reader=ref(__file__),contract=prior['contract'],
                original_positions=108,additional_positions=12,current_positions=120,current_positive_cases=31,
                negative_controls=negatives,source=reg['source']['sha256'],
                B05_complete=False,C08_complete=False,full_S0_S6_complete=False)
    output=B/'independent-verification.json';assert not output.exists();write(output,result)
    print(result['status'])


if __name__=='__main__':main()
