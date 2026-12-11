"""Independent read of the finite B05 predecessor Release dependency leaf."""
import hashlib
import json
from pathlib import Path
import subprocess
import sys

R = Path(__file__).resolve().parents[3]
sys.path.insert(0,str(R/'tools'))
from engine_build_provenance import source_snapshot
B = R/'build/desktop-msvc/s4-blockmerge-source/b05-c07-predecessor-release-r1'


def read(p):
    return json.loads(Path(p).read_text(encoding='utf-8-sig'))


def ref(p):
    x=Path(p).read_bytes()
    return dict(path=str(p),bytes=len(x),sha256=hashlib.sha256(x).hexdigest())


def verify(r):
    assert ref(r['path'])==r,r['path']
    return Path(r['path'])


def main():
    summary=read(B/'summary.json')
    registration=read(verify(summary['registration']))
    assert source_snapshot(R)==registration['source']
    for k in ('contract','driver','old19','isolation_registration'):
        verify(registration[k])
    for value in summary['executables'].values():verify(value)
    build=read(verify(summary['build']))
    assert build['exit_code']==0 and not build['timeout']
    assert build['command']==['cmake','--build','build/desktop-msvc','--config','Release','--target','world_owned_storage_test','root_storage_source_test','column_flow_scheduler_test','--parallel','8']
    for k in ('stdout','stderr'):verify(build[k])
    rows={x['id']:x for x in summary['rows']}
    assert len(rows)==len(summary['rows'])==54
    raw={}
    for name,row in rows.items():
        assert row['status']=='PASS'
        o=read(verify(row['outcome']))
        assert o['exit_code']==0 and not o['timeout'] and o['seconds']<=1200
        assert o['command'][0] in {v['path'] for v in summary['executables'].values()}
        for k in ('stdout','stderr'):verify(o[k])
        if row['raw']:
            raw[name]=read(verify(row['raw']))
            assert row['raw']['path'] in o['command']
        else:
            assert name=='scheduler'
            assert Path(o['stdout']['path']).read_text(encoding='utf-8').endswith('column_flow_scheduler_test: OK\n')
    old19=read(registration['old19']['path'])['cases']
    full=raw['full19']['cases']
    assert len(full)==19
    positions=[]
    for i,(current,old) in enumerate(zip(full,old19)):
        assert current['selected_case']==i and current['selected_prefix']==-1
        assert current['request_sizes']==old['request_sizes']
        assert all(current[k] is True for k in ('passed','semantic_source_before_node','common_source_before_node','same_input_retry_complete','data_preserved'))
        for p in range(len(old['request_sizes'])):
            name=f'flow40/{i:02d}-{p:02d}'
            item=raw[name]
            assert item['selected_case']==i and item['selected_prefix']==p
            assert item['status'].startswith('PASS') and item['passed']
            assert item['data_preserved'] and item['same_input_retry_complete']
            assert item['refusal']['accepted_owner_and_data_preserved']
            assert item['refusal']['ordinary_refusals']>0
            positions.append([i,p])
    assert len(positions)==40
    common=raw['common']
    assert [x['id'] for x in common['cases']]==['D1','D2','D3','D4','D5']
    assert all(x['passed'] for x in common['cases'])
    layout=common['layout_before_gate']
    assert [layout[k] for k in ('node','sentinel','fixed_source','world_expected','world_coallocated_expected')]==[304,304,344,19744,19760]
    assert raw['provenance']['boundary_checks']==[True]*3
    assert [x['id'] for x in raw['provenance']['cases']]==['P1','P2','P3']
    for key in ('world','root','common','provenance'):assert raw[key]['status'].startswith('PASS')
    isolated=read(registration['isolation_registration']['path'])['cases']
    assert len(isolated)==8
    for row in isolated:
        accepted=read(verify(row['qualified_positive']))
        current=raw['isolation8/'+row['id']]
        assert current==accepted and current['query_requests']==0 and current['owner_ticket_and_source_preserved']
    # Exact remaining dependency boundary: these entire accepted producer and
    # fixture files are unchanged. Shared renderer paths are separately OPEN.
    unchanged=[]
    for p in ['src/World/Streaming/ColumnFlowExecutor.cpp','src/World/Streaming/ColumnFlowExecutor.h',
              'src/World/Streaming/ColumnFlowScheduler.h','src/World/Core/MarkRelitInstall.cpp',
              'src/Test/ColumnFlowActualWriterFixture.h','src/Test/ColumnFlowSourceContextFixture.h',
              'src/App/Platform/TerrainSaveFailureProbe.h']:
        old=subprocess.check_output(['git','show','4b24b99dfbfb949583f84364cdb30ae4265bbd3d:'+p],cwd=R).decode('utf-8').replace('\r\n','\n')
        assert old==(R/p).read_text(encoding='utf-8'),p
        unchanged.append(ref(R/p))
    assert source_snapshot(R)==registration['source']
    result=dict(status='PASS_INDEPENDENT_PREDECESSOR_RELEASE54_SHARED_NATIVE_DEPENDENCIES_OPEN',
                summary=ref(B/'summary.json'),reader=ref(__file__),original40_positions=positions,
                current_flow19_arrays_identical=True,current_isolation8_raw_identical=True,
                exact_unchanged_sources=unchanged,C07_complete=False,C08_complete=False,
                B05_complete=False,full_S0_S6_complete=False)
    output=B/(sys.argv[1] if len(sys.argv)>1 else 'independent-verification.json')
    assert not output.exists(),str(output)
    output.write_text(json.dumps(result,indent=2)+'\n',encoding='utf-8')
    print(result['status'])


if __name__=='__main__':main()
