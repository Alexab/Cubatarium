"""Offline exact51/817 raw/process/source C08 unit join; no engine runs."""
import copy
import hashlib
import json
from pathlib import Path
import subprocess
import sys

R=Path(__file__).resolve().parents[3]
sys.path.insert(0,str(R/'tools'))
from b05_current_refusal_check import assess
B=R/'build/desktop-msvc/s4-blockmerge-source'
D=R/'docs/streaming'


def read(p):return json.loads(Path(p).read_text(encoding='utf-8-sig'))
def ref(p):
    p=Path(p);x=p.read_bytes()
    return dict(path=str(p),sha256=hashlib.sha256(x).hexdigest(),bytes=len(x))
def verify(x):
    assert ref(x['path'])==x,x['path']
    return Path(x['path'])
def process(row):
    outcome=read(verify(row['outcome']))
    for k in ('stdout','stderr'):verify(outcome[k])
    assert outcome['exit_code']==0 and not outcome['timeout']
    value=read(verify(row['raw']))
    assert row['raw']['path'] in outcome['command']
    return value,outcome


def main():
    destination=B/'b05-c08-unit-join-r1'
    assert not destination.exists()
    cb=read(B/'b05-current-callback31-r1/summary.json')
    positive=read(B/'b05-current-physical20-positive-r1/summary.json')
    refusal=read(B/'b05-current817-r3/summary.json')
    membership=read(verify(positive['membership']))
    assert refusal['membership']==positive['membership']
    assert cb['source_head']==positive['source_head']==refusal['source_head']
    assert not subprocess.check_output(['git','diff',positive['source_head'],'--','src','cmake','CMakeLists.txt','vcpkg.json','vcpkg-configuration.json'],cwd=R,text=True).strip()
    for summary in (cb,positive,refusal):
        verify(summary['executable'])
        assert summary['executable']['sha256']==positive['executable']['sha256']
        assert summary['frozen']
    indices=set()
    for row in cb['rows']:
        value,outcome=process(row);i=row['index']
        assert i not in indices and value['selected_case']==i and value['selected_prefix']==-1
        indices.add(i)
        assert all(value[k] is True for k in ('passed','common_source_before_node','semantic_source_before_node','data_preserved','same_input_retry_complete','hot_source_preserved','mask_union_preserved'))
        after=value['publication_after'];target=after['target_demand']
        assert after['current_publication'] and after['drawable'] and after['current_inputs']
        assert target['face_mask']==0 and target['published_coverage']>=target['desired_coverage']
        assert value['actual_gl']['major']>=3 and value['actual_gl']['query_error']==0
        if i==1:assert value['profile']=='flat' and after['binding_installed'] is False
        else:assert after['settled'] and after['live_binding']
        if i in (0,1,3,4):assert value['continuation_prerequisites']['terrain_complete'] and target['delivery_owners']['held'] is False
        if i in (10,11):assert value['peer_edits_preserved']
        if i in (12,20,28):
            consumer=value['consumer']
            assert consumer['record_present'] is False and consumer['demand_present'] is False and consumer['queue']==0
    cases={x['id']:x for x in membership['cases']}
    assert len(positive['rows'])==20
    for row in positive['rows']:
        value,outcome=process(row);i=row['index']
        assert i not in indices and value['selected_case']==i and value['selected_prefix']==-1
        indices.add(i)
        assert value['status'].startswith('PASS') and 'exception' not in value
        assert value['request_sizes']==cases[row['id']]['request_sizes']
        assert value['consumer']['complete'] is True
        if i<36:assert value['source_before_node'] is True
    assert indices==set(range(51))
    expected={(c['id'],p) for c in membership['cases'] for p in c['cutoffs']}
    assert len(expected)==817
    seen=set();negatives=[]
    for row in refusal['rows']:
        key=row['id'],row['prefix'];assert key not in seen and key in expected
        seen.add(key);value,outcome=process(row)
        assert all(assess(cases[row['id']],row['prefix'],value,outcome['exit_code'],outcome['timeout']).values()),key
        if row['prefix']==0 and row['id'] in ('O03','O48','O50'):
            bad=copy.deepcopy(value);bad['selected_prefix']=1
            assert not all(assess(cases[row['id']],0,bad,0,False).values())
            negatives.append(dict(case=row['id'],mutation='selected_prefix',rejected=True))
    assert seen==expected
    result=dict(status='PASS_INDEPENDENT_CURRENT51_AND_ORIGINAL817_UNIT_JOIN_NATIVE_C08_OPEN',
                contract=ref(D/'S4_02_B05_C08_UNIT_JOIN_CONTRACT_2026_12_11.json'),reader=ref(__file__),
                callbacks=ref(B/'b05-current-callback31-r1/summary.json'),positives=ref(B/'b05-current-physical20-positive-r1/summary.json'),refusals=ref(B/'b05-current817-r3/summary.json'),
                current_operations=51,original_refusals=817,negative_controls=negatives,
                B05_complete=False,C08_complete=False,full_S0_S6_complete=False)
    destination.mkdir()
    (destination/'verification.json').write_text(json.dumps(result,indent=2)+'\n',encoding='utf-8')
    print(result['status'])


if __name__=='__main__':main()
