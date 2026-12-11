"""Independent scoped exact-key/refusal/source bridge; no whole M05 claim."""
import copy
import hashlib
import json
from pathlib import Path
import re
import runpy
import subprocess
import sys

R=Path(__file__).resolve().parents[3];H=R/'build/desktop-msvc/s4-blockmerge-source';B=H/'n14-m05-coalescing-r2'
sys.path.insert(0,str(R/'tools'))
from engine_build_provenance import source_snapshot
REFS={}
def ref(p):
    p=Path(p);b=p.read_bytes();v=dict(path=str(p),sha256=hashlib.sha256(b).hexdigest(),bytes=len(b));REFS[v['path']]=v;return v
def read(p):ref(p);return json.loads(Path(p).read_text(encoding='utf-8-sig'))
def verify(v):assert ref(v['path'])==v,v['path'];return Path(v['path'])
def linked(v):return read(verify(v))
def fixed(v):
    assert v['status']=='PASS_SCOPED_M05_EXACT_COORDINATE_COALESCING_REQUIRES_SOURCE_AND_LIFECYCLE_JOINS' and 'exception' not in v
    coords=[tuple(x) for x in v['coordinates']];assert len(coords)==len(set(coords))==v['unique_coordinates']==14
    assert (0,0,0) in coords and (4194304,0,0) in coords and (-4194305,0,0) in coords and (0,1024,0) in coords
    for axis in range(3):assert any(p[axis]==-(1<<31) for p in coords) and any(p[axis]==(1<<31)-1 for p in coords)
    assert v['key_payload_bytes']==12 and v['hot_requests']==0 and v['actual_frame_clear'] and v['next_frame_readmitted']
    assert v['incremental_membership_live_bytes']>0 and v['incremental_membership_peak_bytes']>=v['incremental_membership_live_bytes']
    assert v['constructor_storage_included'] is False and v['coordinator_inline_bytes']>0
    requests=v['request_sizes'];n=len(requests);assert n==v['original_cutoffs'] and n>=14 and all(x>0 for x in requests)
    assert len(v['refusal_results'])==n
    for i,x in enumerate(v['refusal_results']):assert x['prefix']==i and x['refused'] and x['refusals']==1 and x['membership_preserved'] and x['same_input_retry']


def main():
    summary=read(B/'summary.json');assert summary['status']=='PASS_M05_COALESCING_AND_DEPENDENCY3_REQUIRES_INDEPENDENT_JOIN'
    reg=linked(summary['registration']);assert source_snapshot(R)==reg['source']
    for key in ('contract','baseline','driver','adapter','prior_compile_failure','prior_registration'):verify(reg[key])
    prior=linked(reg['prior_compile_failure']);assert prior['exit_code']==1 and not prior['timeout']
    baseline=linked(reg['baseline']);assert baseline['status']=='PASS_SOURCE_BOUND_LEGACY_KEY_COLLISION_COUNTEREXAMPLES_NO_RUNTIME_CLAIM'
    assert baseline['production_expression_count']==3 and len(baseline['counterexamples'])==4
    def old(path):return subprocess.check_output(['git','show',baseline['head']+':'+path],cwd=R).decode('utf-8').replace('\r\n','\n')
    for item in baseline['source_files']:
        path=Path(item['path']).relative_to(R).as_posix();raw=old(path).encode()
        assert any(hashlib.sha256(b).hexdigest()==item['sha256'] and len(b)==item['bytes'] for b in (raw,raw.replace(b'\n',b'\r\n')))
    text=old('src/World/Streaming/ChunkEmergeCoordinator.cpp')
    expressions=re.findall(r'const uint64_t col_key\s*=\s*(.*?);',text,re.S)
    assert [re.sub(r'\s+','',x) for x in expressions]==[re.sub(r'\s+','',x) for x in baseline['expressions']]
    def key(p):
        x,y,z=p;return (((x&0xffffffff)<<42)|((z&0xffffffff)<<10)|((y+512)&1023))&((1<<64)-1)
    for row in baseline['counterexamples']:assert row['first']!=row['second'] and key(row['first'])==row['first_key']==row['second_key']==key(row['second'])
    pattern=r'(?P<indent> *)const uint64_t col_key =\n.*?0x3FFull\);\n(?P=indent)if \(!SeaSeamRemeshCoalesceCols.insert\(col_key\).second\)'
    matches=list(re.finditer(pattern,text,re.S));assert len(matches)==3
    for match,coord in reversed(list(zip(matches,['peer','n','n']))):text=text[:match.start()]+match['indent']+f'if (!SeaSeamRemeshCoalesceCols.insert({coord}).second)'+text[match.end():]
    assert text==(R/'src/World/Streaming/ChunkEmergeCoordinator.cpp').read_text(encoding='utf-8')
    header=old('src/World/Streaming/ChunkEmergeCoordinator.h').replace('  friend struct CoordinatorCoverageWriterProbe;','  friend struct CoordinatorCoverageWriterProbe;\n  friend struct BoundaryRepairEnvelopeProbe;').replace('std::unordered_set<uint64_t> SeaSeamRemeshCoalesceCols;','std::unordered_set<glm::ivec3, IVec3Hash> SeaSeamRemeshCoalesceCols;').replace('/// R06 E0: one sea-seam remesh dirty per peer column per emerge tick.','/// One sea-seam remesh per exact signed peer section per emerge tick.')
    assert header==(R/'src/World/Streaming/ChunkEmergeCoordinator.h').read_text(encoding='utf-8')
    for p in ('src/World/Streaming/ChunkEmergeCoordinator.cpp','src/World/Streaming/ChunkEmergeCoordinator.h','src/Test/BoundaryRepairEnvelopeFixture.h','src/Test/Native/CoordinatorCoverageWriterCases.h'):ref(R/p)
    build=linked(summary['build']);assert build['exit_code']==0 and not build['timeout'] and build['seconds']<=1200 and build['command']==reg['build']
    for k in ('stdout','stderr'):verify(build[k])
    verify(summary['executable']);raws={}
    for row in summary['rows']:
        outcome=linked(row['outcome']);assert outcome['exit_code']==0 and not outcome['timeout'] and outcome['seconds']<=1200
        for k in ('stdout','stderr'):verify(outcome[k])
        assert outcome['command'][0]==summary['executable']['path'] and row['executable']==summary['executable']
        raw=linked(row['raw']);assert raw['status'].startswith('PASS') and 'exception' not in raw;raws[row['case']]=raw
    assert set(raws)=={'coalescing','common','lifecycle'};fixed(raws['coalescing'])
    assert len(raws['common']['cases'])==5 and all(x['passed'] for x in raws['common']['cases'])
    pricing=next(x for x in raws['common']['cases'] if x['id']=='D5')['detail'];assert [pricing[k] for k in ('record_node_bytes','record_sentinel_bytes','fixed_store_source_bytes','world_bytes','world_coallocated_bytes')]==[304,304,344,19744,19760]
    runpy.run_path(str(Path(__file__).with_name('m04_b06_verify.py')))['lifecycle'](raws['lifecycle'])
    negatives=[]
    for name in ('coordinate-alias','lost-membership','retry','frame-clear'):
        bad=copy.deepcopy(raws['coalescing'])
        if name=='coordinate-alias':bad['coordinates'][1]=bad['coordinates'][0]
        elif name=='lost-membership':bad['refusal_results'][0]['membership_preserved']=False
        elif name=='retry':bad['refusal_results'][-1]['same_input_retry']=False
        else:bad['actual_frame_clear']=False
        try:fixed(bad)
        except AssertionError:negatives.append(dict(mutation=name,rejected=True))
        else:raise AssertionError('unrejected key control '+name)
    assert source_snapshot(R)==reg['source']
    out=dict(status='PASS_SCOPED_M05_EXACT_KEY_SOURCE_REFUSAL_AND_STORAGE_DEPENDENCY_BRIDGE',summary=ref(B/'summary.json'),reader=ref(__file__),contract=reg['contract'],source_sha256=reg['source']['sha256'],production_ingresses_changed=3,legacy_alias_counterexamples=4,actual_distinct_coordinates=14,original_refusal_positions=raws['coalescing']['original_cutoffs'],request_sizes=raws['coalescing']['request_sizes'],coordinator_inline_bytes=raws['coalescing']['coordinator_inline_bytes'],incremental_membership_live_bytes=raws['coalescing']['incremental_membership_live_bytes'],negative_reader_controls=negatives,affected_release_routes=3,refs=list(REFS.values()),C03_complete=False,M05_complete=False,N14_complete=False,full_S0_S6_complete=False,remaining='C01 full source/envelope map;C02 checked arithmetic;C03 full owner pricing/actual ingress dependency join;C04 physical queue/recovery;C05 lifecycle9;C06 controls;C07 native/dependency qualification;C08 aggregate. No whole M05 acceptance or old native case relabel.')
    path=B/'independent-verification.json';assert not path.exists();path.write_text(json.dumps(out,indent=2)+'\n',encoding='utf-8');print(out['status'])


if __name__=='__main__':main()
