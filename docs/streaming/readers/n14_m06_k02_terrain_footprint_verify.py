"""Independent exact extent arithmetic and current original cooperative source join."""
import copy,hashlib,json,subprocess,sys
from pathlib import Path
R=Path(__file__).resolve().parents[3];B=R/'build/desktop-msvc/s4-blockmerge-source/n14-m06-k02-terrain-footprint-r1'
sys.path.insert(0,str(R/'tools'))
from engine_build_provenance import source_snapshot,validate_record
refs={}
def read(p):return json.loads(Path(p).read_text(encoding='utf-8-sig'))
def ref(p):
    p=Path(p);b=p.read_bytes();v=dict(path=str(p),bytes=len(b),sha256=hashlib.sha256(b).hexdigest());refs[str(p)]=v;return v
def linked(v):assert ref(v['path'])==v;return read(v['path'])
def process(v,limit=1200):
    assert v['exit_code']==0 and not v['timeout'] and 0<v['seconds']<=limit
    assert ref(v['stdout']['path'])==v['stdout'] and ref(v['stderr']['path'])==v['stderr']
def footprint(v):
    assert v['status']=='PASS_CHECKED_WORLDGEN_FOOTPRINT_TERRAIN_CLOSURE_OPEN' and 'exception' not in v and not v['K02_complete'] and not v['M06_complete']
    assert [x['id'] for x in v['cases']]==['W01','W02','W03','W04'] and all(x['passed'] for x in v['cases'])
    a,b,c,d=[x['detail'] for x in v['cases']]
    assert a==dict(axis_extents=361,alignment_phases=16,extent_pairs=130321,legacy_supported_results_preserved=True)
    assert b==dict(full_signed_axis_upper=2**60+1,negative_magnitude_upper=2**59+1,exact_product=2**64-1,above_product_rejected=True,two_full_axes_rejected=True)
    assert c==dict(unsupported_extents=6,strict_legacy_exceptions=12,unaddressable_generation_still_rejected=True)
    assert d==dict(queries=8,query_allocations=0,extent_bytes=32,new_data_fields=0)
def main():
    assert not (B/'verification.json').exists();s=read(B/'summary.json');ref(B/'summary.json');reg=linked(s['registration']);linked(reg['contract']);assert ref(reg['driver']['path'])==reg['driver']
    current=source_snapshot(R);assert reg['source']==current
    process(read(B/'build/outcome.json'));ref(B/'build/outcome.json');assert ref(s['executable']['path'])==s['executable'];rows={}
    for row in s['rows']:
        process(linked(row['outcome']));rows[row['id']]=linked(row['raw'])
    assert set(rows)=={'footprint','original-cooperative'};footprint(rows['footprint']);v=rows['original-cooperative']
    assert v['status']=='PASS_SCOPED_N12_I_K01_CHECKED_COOPERATIVE_BOUNDS' and 'exception' not in v and v['boundary_checks']==[True,True,True]
    assert v['oracle_union_cases']==36 and v['source_query_count']==8 and v['source_query_requests']==0 and v['actual_saved_edits_preserved']
    assert [v[k] for k in ('flat_direct_columns','flat_worker_columns','legacy_plus_flat','spatial_disk_columns','spatial_plus_flat','wide_direct_columns','wide_worker_columns')]==[49,49,52,25,49,110,120]
    prior=reg['prior_source'];changes={p for p in set(prior['files'])|set(current['files']) if prior['files'].get(p)!=current['files'].get(p)}
    header='src/WorldGen/Core/WorldGenWriteExtent.h';cli='src/Test/WorldOwnedStorageTest.cpp';fixture='src/Test/WorldGenWriteFootprintBoundFixture.h'
    assert changes=={header,cli,fixture}
    def old(p):
        blob=subprocess.check_output(['git','show',reg['head']+':'+p],cwd=R);versions=[v for v in (blob,blob.replace(b'\n',b'\r\n')) if hashlib.sha256(v).hexdigest()==prior['files'][p]];assert versions,p
        out=B/'prior-source'/p;out.parent.mkdir(parents=True,exist_ok=True)
        if out.exists():assert out.read_bytes()==versions[0]
        else:out.write_bytes(versions[0])
        ref(out);return blob.decode('utf-8').replace('\r\n','\n')
    before=old(header);after=(R/header).read_text(encoding='utf-8')
    prefix=after[:after.index('  std::optional<uint64_t> CheckedMaxSampleColumns()')]
    for inc in ('#include <limits>\n','#include <optional>\n','#include <stdexcept>\n'):prefix=prefix.replace(inc,'')
    assert prefix==before[:before.index('  uint64_t MaxSampleColumns()')]
    assert after[after.index('struct WorldGenWriteExtents'):]==before[before.index('struct WorldGenWriteExtents'):]
    # Unsigned distances/magnitudes and division/remainder rounding are defined at endpoints.
    for token in ('uint64_t(hi) - uint64_t(lo)','uint64_t{0} - uint64_t(lo)','distance/CHUNK_SIZE+uint64_t(distance%CHUNK_SIZE!=0)','max)()/height','throw std::overflow_error','min_x<=0&&max_x>=0&&min_z<=0&&max_z>=0'):assert token in after
    assert 'hi - lo +' not in after and '-lo +' not in after
    text=(R/cli).read_text(encoding='utf-8');start=text.index('    if(argc==3&&std::string(argv[1])=="--worldgen-write-footprint-bound")\n');end=text.index('    if(argc==3&&std::string(argv[1])=="--column-terrain-public-admission")\n',start)
    assert (text[:start]+text[end:]).replace('#include "Test/WorldGenWriteFootprintBoundFixture.h"\n','')==old(cli)
    for p in changes:ref(R/p)
    p='src/App/Platform/TerrainSaveFailureProbe.h';assert current['files'][p]==prior['files'][p];text=(R/p).read_text(encoding='utf-8');ref(R/p)
    assert 'footprint->synchronous_sample.MaxSampleColumns()' in text and 'footprint->worker_sample.AlignedChunkColumns()' in text
    for p in ('src/World/Core/World.h','src/World/Core/World.cpp','src/World/Streaming/WorldStreaming.h','src/World/Streaming/WorldStreaming.cpp','src/World/Chunks/GenerationColumnWriteSource.h'):
        assert current['files'][p]==prior['files'][p];ref(R/p)
    canonical=read(B/'canonical-summary.json');ref(B/'canonical-summary.json');process(linked(canonical['outcome']),2400)
    assert ref(canonical['executable']['path'])==canonical['executable'];provenance=linked(canonical['provenance']);validate_record(provenance,current,Path(canonical['executable']['path']));validate_record(provenance,current,R/'bin/Cubatarium.exe')
    controls=[]
    for case,key,value in [(0,'extent_pairs',130320),(0,'legacy_supported_results_preserved',False),(1,'exact_product',2**64-2),(1,'above_product_rejected',False),(2,'strict_legacy_exceptions',11),(2,'unaddressable_generation_still_rejected',False),(3,'query_allocations',1),(3,'extent_bytes',40)]:
        bad=copy.deepcopy(rows['footprint']);bad['cases'][case]['detail'][key]=value
        try:footprint(bad)
        except AssertionError:controls.append(dict(case=case+1,operand=key,expected_rejection=True))
        else:raise AssertionError(key)
    result=dict(status='PASS_CHECKED_FUTURE_WORLDGEN_FOOTPRINT_ONLY',references=list(refs.values()),negative_reader_controls=controls,
                supported_extent_pairs=130321,exact_maximum_product=2**64-1,strict_unknown_exceptions=12,extent_bytes_unchanged=32,
                source_sha256=current['sha256'],numeric_components_complete=4,K02_complete=False,M06_complete=False,N14_complete=False)
    (B/'verification.json').write_text(json.dumps(result,indent=2)+'\n',encoding='utf-8');print(json.dumps({k:result[k] for k in ('status','supported_extent_pairs','numeric_components_complete')}))
if __name__=='__main__':main()
