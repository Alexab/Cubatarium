"""Independent exact interest contribution/legacy predicate and Release proof."""
import copy,hashlib,json,subprocess,sys
from pathlib import Path
R=Path(__file__).resolve().parents[3];D=R/'docs/streaming';B=R/'build/desktop-msvc/s4-blockmerge-source/n14-m06-k02-interest-r2';REFS={}
sys.path.insert(0,str(R/'tools'))
from engine_build_provenance import source_snapshot,validate_record
REFS={}
def ref(p):
    p=Path(p);b=p.read_bytes();v=dict(path=str(p.resolve()),sha256=hashlib.sha256(b).hexdigest(),bytes=len(b));REFS[v['path']]=v;return v
def read(p):ref(p);return json.loads(Path(p).read_text(encoding='utf-8-sig'))
def verify(v):assert ref(v['path'])==v,v['path'];return Path(v['path'])
def linked(v):return read(verify(v))
def process(v,limit=1200):
    assert v['exit_code']==0 and not v['timeout'] and 0<v['seconds']<=limit
    verify(v['stdout']);verify(v['stderr'])
def interest(v):
    assert v['status']=='PASS_CURRENT_INTEREST_DOMAIN_ONLY_OTHER_FOUR_K02_CONTRIBUTIONS_OPEN' and 'exception' not in v and not v['K02_complete'] and not v['M06_complete']
    assert [r['id'] for r in v['cases']]==['I01','I02','I03','I04'] and all(r['passed'] for r in v['cases'])
    cases={r['id']:r['detail'] for r in v['cases']};assert cases['I01']==dict(domains=648,actual_guard_comparisons=187272)
    e=cases['I02'];assert len(e['endpoints'])==7 and e['total_actual_guard_comparisons']==187615 and e['full_grid_overflow_rejected'] and e['inverted_rejected']
    for row in e['endpoints']:
        r=max(0,row['radius']);x,z=row['focus']
        # Python unbounded integers are independent of the C++ narrowing and
        # checked product. Intersect the actual integer grid with the square.
        expected=len(range(max(-(1<<31),x-r),min((1<<31)-1,x+r)+1))*len(range(max(-(1<<31),z-r),min((1<<31)-1,z+r)+1))
        assert row['columns']==expected
    p=cases['I03'];assert p['actual_columns']==49 and p['queries']==8 and p['query_requests']==0
    for name in ('strong_count_preserved','missing_source_rejected','foreign_world_rejected','actual_frame_stale_rejected'):assert p[name]
    e=cases['I04'];assert e['actual_owner_expired'] and e['source_inline_bytes']>0 and e['new_owner_fields']==e['new_record_fields']==0
def main():
    assert not (B/'verification.json').exists()
    summary=read(B/'summary.json');reg=linked(summary['registration']);linked(reg['contract']);verify(reg['driver']);verify(summary['executable']);current=source_snapshot(R);assert reg['source']==current
    linked(reg['fixture_access_addendum']);failed=linked(reg['prior_compile_failure']);assert failed['exit_code']==1 and not failed['timeout'];verify(failed['stdout']);verify(failed['stderr'])
    assert 'error C2248' in Path(failed['stdout']['path']).read_text(encoding='utf-8-sig')
    build=read(B/'build/outcome.json');process(build);assert build['command']==['cmake','--build','build/desktop-msvc','--config','Release','--target','world_owned_storage_test','--parallel','8']
    rows={}
    for row in summary['rows']:
        raw=linked(row['raw']);out=linked(row['outcome']);process(out);assert out['command']==[summary['executable']['path'],row['route'],row['raw']['path']];rows[row['id']]=raw
    assert set(rows)=={'interest','original-retention'};interest(rows['interest'])
    old=rows['original-retention'];assert old['status']=='PASS_FOCUSED_M01_REQUIRES_AFFECTED_CONTROL_AND_COMMITTED_WITNESS' and 'exception' not in old
    assert old['boundary_checks']==[True,True,True] and [x['id'] for x in old['cases']]==['G'+str(i) for i in range(1,8)] and all(x['passed'] for x in old['cases'])
    g={x['id']:x['detail'] for x in old['cases']};assert g['G2']['signed_interest_cases']==10 and g['G2']['negative_radius_clamped'] and g['G2']['int_endpoints']
    assert g['G7']['queries_per_state']==8 and g['G7']['empty_query_requests']==0 and g['G7']['forged_controls']==13 and g['G7']['actual_frame_foreign_expired_replacement']
    assert [g['G7'][k] for k in ('record_sentinel_bytes','record_node_bytes','record_payload_bytes','new_per_record_fields')]==[304,304,240,0]
    # Exact inverse pins the sole changed production predicate. The domain is
    # the intersection of |column-focus|<=max(0,radius) on each independent
    # int32 axis. All inputs are int32,so widened subtraction/addition cannot
    # overflow int64. Read produces spans<=2*INT_MAX+1;their product<uint64 max.
    changed={p for p in set(current['files'])|set(reg['prior_source']['files']) if current['files'].get(p)!=reg['prior_source']['files'].get(p)}
    stream='src/World/Streaming/WorldStreaming.cpp';header='src/World/Streaming/ColumnRetentionOwnerSource.h';cli='src/Test/WorldOwnedStorageTest.cpp'
    assert changed=={stream,header,cli,'src/World/Streaming/ColumnInterestDomain.h','src/Test/ColumnInterestDomainFixture.h'}
    def prior(p):
        blob=subprocess.check_output(['git','show',reg['head']+':'+p],cwd=R)
        expected=reg['prior_source']['files'][p]
        variants=[v for v in (blob,blob.replace(b'\n',b'\r\n')) if hashlib.sha256(v).hexdigest()==expected];assert variants,p
        target=B/'prior-source'/p;target.parent.mkdir(parents=True,exist_ok=True)
        if target.exists():assert target.read_bytes()==variants[0]
        else:target.write_bytes(variants[0])
        ref(target);return blob.decode('utf-8').replace('\r\n','\n')
    text=(R/stream).read_text(encoding='utf-8');new='return ColumnInterestDomain::Read(focus,radius).Contains(column);';legacy='return std::max(std::abs(int64_t(column.x)-focus.x),std::abs(int64_t(column.y)-focus.z))<=std::max(0,radius);'
    assert text.count(new)==1 and text.replace(new,legacy)==prior(stream)
    member='  // Valid only for this borrowed source\'s focus/radius. Consumers still bind\n  // it to the actual world/frame with IsColumnRetentionOwnerSourceCurrent.\n  // Other coarse owners require their own producer ceilings.\n  std::optional<uint64_t> InterestColumnsUpper() const noexcept\n  {return Known()?ColumnInterestDomain::Read(focus,radius).ColumnsUpper():std::nullopt;}\n'
    text=(R/header).read_text(encoding='utf-8');assert text.count(member)==1 and text.replace(member,'').replace('#include "World/Streaming/ColumnInterestDomain.h"\n','')==prior(header)
    text=(R/cli).read_text(encoding='utf-8');begin=text.index('    if(argc==3&&std::string(argv[1])=="--column-interest-domain-bound")\n');end=text.index('    if(argc==3&&std::string(argv[1])=="--column-retention-owner-source")\n',begin)
    assert (text[:begin]+text[end:]).replace('#include "Test/ColumnInterestDomainFixture.h"\n','')==prior(cli)
    for p in changed:ref(R/p)
    helper=(R/'src/World/Streaming/ColumnInterestDomain.h').read_text(encoding='utf-8')
    for token in ('std::numeric_limits<int>::digits==31','std::max(0,radius)','int64_t(focus.x)-r','int64_t(focus.x)+r','int64_t(focus.z)-r','int64_t(focus.z)+r','x>UINT64_MAX/z','return x*z;'):assert token in helper
    assert ((1<<32)-1)**2<(1<<64) and (1<<32)**2>(1<<64)-1
    canonical=read(B/'canonical-summary.json');out=linked(canonical['outcome']);process(out,2400);assert out['command'][1:]==['-B','tools/release_build_with_provenance.py']
    validate_record(linked(canonical['provenance']),current,verify(canonical['executable']));validate_record(linked(canonical['provenance']),current,R/'bin/Cubatarium.exe')
    controls=[]
    for name in ('wrong-cardinality','missing-overflow','passive-allocation','strong-owner','missing-source','expired-source'):
        bad=copy.deepcopy(rows['interest']);groups={r['id']:r['detail'] for r in bad['cases']}
        if name=='wrong-cardinality':groups['I02']['endpoints'][0]['columns']=2
        elif name=='missing-overflow':groups['I02']['full_grid_overflow_rejected']=False
        elif name=='passive-allocation':groups['I03']['query_requests']=1
        elif name=='strong-owner':groups['I03']['strong_count_preserved']=False
        elif name=='missing-source':groups['I03']['missing_source_rejected']=False
        else:groups['I04']['actual_owner_expired']=False
        try:interest(bad)
        except AssertionError:controls.append(name)
        else:raise AssertionError('unrejected interest reader mutation '+name)
    assert source_snapshot(R)==current
    result=dict(status='PASS_M06_K02_INTEREST_COMPONENT_CURRENT_SOURCE_AND_RELEASE',source_sha256=current['sha256'],summary=ref(B/'summary.json'),reader=ref(__file__),contract=reg['contract'],signed_guard_comparisons=187615,interest_domains=655,source_projection_exact=True,existing_M01_groups_pass=7,passive_queries=8,new_per_record_fields=0,new_fixed_owner_fields=0,negative_controls=controls,refs=list(REFS.values()),interest_given_radius_complete=True,K02_complete=False,M06_complete=False,N14_complete=False,A05_complete=False,whole_N_qualified=False,full_S0_S6_complete=False,remaining_K02=['terrain predecessor/admitted ingress','generation pending capacity','async relight real protected column admission/conservation','IO producer obligations and complete five-source binding'])
    (B/'verification.json').write_text(json.dumps(result,indent=2)+'\n',encoding='utf-8');print(result['status'],len(REFS),'references',len(controls),'reader controls')
if __name__=='__main__':main()
