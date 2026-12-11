"""Full C03 requested-owner pricing and three exact shared-mutator source bindings."""
import copy
from pathlib import Path
import runpy
import subprocess
import traceback

ctx=runpy.run_path(str(Path(__file__).with_name('n14_m05_arithmetic_verify.py')))
old=runpy.run_path(str(Path(__file__).with_name('n14_m05_coalescing_verify.py')))
life=runpy.run_path(str(Path(__file__).with_name('m04_b06_verify.py')))
R=ctx['R'];D=R/'docs/streaming';B=ctx['B'].with_name('n14-m05-c03-owner-pricing-r3')
ref,read,verify,linked,outcome=(ctx[k] for k in ('ref','read','verify','linked','outcome'))
def pricing(v):
    assert v['status']=='PASS_SCOPED_M05_FULL_COALESCING_OWNER_PRICE_REQUIRES_INGRESS_SOURCE_JOIN' and 'exception' not in v
    assert v['constructor_storage_included'] and v['inline_owner_already_embedded']
    assert v['key_payload_bytes']==12 and v['node_request_bytes']==32
    assert 0<v['owner_inline_bytes']<=v['coordinator_inline_bytes']==696
    assert not v['actual_callback_execution'] and not v['producer_cardinality_bound']
    for key in ('allocation_free_source_queries_under_refusal','duplicate_requests0','frame_clear_requests0','actual_destructor_retired0','separately_owned_flow_executor_prewarmed'):assert v[key]
    samples=v['samples'];assert len(samples)==18
    ctor=v['constructor_requests'];assert ctor==13 and v['heap_constructor_requests']==ctor+1
    assert samples[0]['members']==0 and samples[0]['buckets']==8 and samples[0]['coalescing_requested']==160
    assert samples[0]['all_constructor_hashes_requested']==984
    assert v['heap_constructor_requested_bytes']==984+696
    base_other=984-160
    for i,s in enumerate(samples):
        assert s['index']==i
        # All observed buckets in this finite history are below the existing
        # 4096-byte STL large-allocation threshold;no alignment slack here.
        assert s['buckets']*16<4096
        expected=(s['members']+1)*32+s['buckets']*16
        assert s['coalescing_requested']==expected
        assert s['all_constructor_hashes_requested']==base_other+expected==s['observed_live']
    assert [s['members'] for s in samples[:15]]==list(range(15))
    assert samples[15]['members']==14 and samples[16]['members']==0 and samples[17]['members']==1
    assert samples[14]['attempts']==samples[15]['attempts']==samples[16]['attempts']
    assert samples[17]['attempts']==samples[16]['attempts']+1
    assert samples[16]['buckets']==samples[15]['buckets']==samples[17]['buckets']==64
    assert v['insertion_requests']==15
    events=v['allocation_events'];assert len(events)==ctor+15
    assert [e['index'] for e in events]==list(range(len(events)))
    running=0
    for e in events[:ctor]:assert e['live_before']==running;running+=e['request']
    assert running==984 and events[10]['request']==16
    for previous,current in zip(samples[:14],samples[1:15]):
        phase=events[previous['attempts']:current['attempts']]
        assert phase[0]['request']==32 and phase[0]['live_before']==previous['observed_live']
        if current['buckets']==previous['buckets']:
            assert len(phase)==1 and current['observed_live']==previous['observed_live']+32
        else:
            assert len(phase)==2 and phase[1]['request']==current['buckets']*16
            assert phase[1]['live_before']==previous['observed_live']+32
            assert current['observed_live']==previous['observed_live']+32+phase[1]['request']-previous['buckets']*16
    assert samples[15]['observed_live']-samples[16]['observed_live']==14*32
    assert v['event_peak']==v['observed_peak']==max(e['live_before']+e['request'] for e in events)
    assert len(v['insertion_refusals'])==15
    for i,x in enumerate(v['insertion_refusals']):
        assert x['prefix']==i and x['refused'] and x['refusals']==1 and x['source_and_membership_preserved'] and x['same_input_retry'] and x['retired0']
    assert len(v['constructor_refusals'])==v['heap_constructor_requests']
    for i,x in enumerate(v['constructor_refusals']):assert x['prefix']==i and all(x[k] for k in ('refused','unwound0','same_input_retry','retired0'))

def main():
    summary=read(B/'summary.json');assert summary['status']=='PASS_M05_C03_PRICING4_AND_CANONICAL_BUILD_REQUIRES_INDEPENDENT_JOIN'
    reg=linked(summary['registration']);assert ctx['source_snapshot'](R)==reg['source']
    contract=linked(reg['contract']);verify(reg['driver']);ref(R/'docs/streaming/readers/n14_m05_c03_owner_pricing_r3_run.py')
    amendment=read(D/'S4_02_M05_C03_DEQUE_PROXY_AMENDMENT_2026_12_11.json');assert amendment['original_model_requested']==968 and amendment['actual_constructor_requested']==984 and not amendment['thresholds_weakened']
    for key in ('deque_source','proxy_source','diagnostic'):verify(amendment[key])
    assert 'class _Deque_val : public _Container_base12' in Path(amendment['deque_source']['path']).read_text()
    for item in amendment['original_attempts']:
        failed=linked(item);assert failed['exit_code']==1 and not failed['timeout'];verify(failed['stdout']);verify(failed['stderr'])
    build=linked(summary['unit_build']);outcome(build,1200);assert build['command']==contract['build']
    raws={}
    for row in summary['rows']:
        verify(row['executable']);v=linked(row['outcome']);outcome(v,1200)
        assert v['command']==[row['executable']['path'],row['selector'],row['raw']['path']]
        raw=linked(row['raw']);assert raw['status'].startswith('PASS') and 'exception' not in raw;raws[row['case']]=raw
    assert list(raws)==['pricing','exact','common','lifecycle'];pricing(raws['pricing']);old['fixed'](raws['exact'])
    assert len(raws['common']['cases'])==5 and all(x['passed'] for x in raws['common']['cases'])
    common=next(x for x in raws['common']['cases'] if x['id']=='D5')['detail'];assert [common[k] for k in ('record_node_bytes','record_sentinel_bytes','fixed_store_source_bytes')]==[304,304,344]
    life['lifecycle'](raws['lifecycle']);layout=raws['lifecycle']['layout'];assert [layout[k] for k in ('record','observed_node','observed_sentinel','fixed_source')]==[240,304,304,344]
    canonical=linked(summary['canonical_build']);outcome(canonical,2400);assert canonical['command'][1:]==['-B','tools/release_build_with_provenance.py']
    record=linked(summary['provenance']);ctx['validate_record'](record,reg['source'],verify(summary['canonical_executable']));ctx['validate_record'](record,reg['source'],R/'bin/Cubatarium.exe')
    def baseline(path):return subprocess.check_output(['git','show',contract['baseline_head']+':'+path],cwd=R).decode('utf-8').replace('\r\n','\n')
    path='src/World/Streaming/ChunkEmergeCoordinator.cpp';actual=(R/path).read_text(encoding='utf-8');expected=baseline(path)
    assert expected.count('SeaSeamRemeshCoalesceCols.insert(peer).second')==1 and expected.count('SeaSeamRemeshCoalesceCols.insert(n).second')==2
    expected=expected.replace('SeaSeamRemeshCoalesceCols.insert(peer).second','TryCoalesceSeaSeamRemesh(peer)').replace('SeaSeamRemeshCoalesceCols.insert(n).second','TryCoalesceSeaSeamRemesh(n)');assert actual==expected
    assert actual.count('TryCoalesceSeaSeamRemesh(')==3 and 'SeaSeamRemeshCoalesceCols.insert(' not in actual
    path='src/World/Streaming/ChunkEmergeCoordinator.h';header=(R/path).read_text(encoding='utf-8');expected=baseline(path)
    method='  bool TryCoalesceSeaSeamRemesh(glm::ivec3 coord)\n  {\n    return SeaSeamRemeshCoalesceCols.insert(coord).second;\n  }\n'
    assert header==expected.replace('private:\n','private:\n'+method,1)
    assert header.count('SeaSeamRemeshCoalesceCols.insert(coord).second')==1
    path='src/Test/BoundaryRepairEnvelopeFixture.h';assert (R/path).read_text(encoding='utf-8')==baseline(path).replace('  using Json=nlohmann::json;','  using Json=nlohmann::json;\n  static Json RunPricing();')
    fixture=R/'src/Test/BoundaryRepairOwnerPricingFixture.h';text=fixture.read_text(encoding='utf-8');ref(fixture)
    for fragment in ('sizeof(std::_Container_proxy)','c.TryCoalesceSeaSeamRemesh(coord)','c.BeginFrame(settings,0.0f,4);','observation::State.fail_after=attempts;','all.requested==observation::State.live','std::make_unique<UChunkEmergeCoordinator>()','model.requested+sizeof(UChunkEmergeCoordinator)==heap_requested'):
        assert fragment in text,fragment
    # Reuse accepted C02 by exact source projection,not a replay or an
    # assertion its old executable was compiled from this new snapshot.
    parent=read(D/'S4_02_M05_C02_COMMITTED_ACCEPTANCE_2026_12_11.json');assert parent['C02_complete'];prior=linked(parent['verification']);read(Path(parent['required_committed_witness']))
    changed=set(subprocess.check_output(['git','diff','--name-only',contract['baseline_head'],'HEAD','--','src','tools','shaders','cmake','CMakeLists.txt'],cwd=R,text=True).splitlines())
    assert changed=={'src/Test/BoundaryRepairEnvelopeFixture.h','src/Test/BoundaryRepairOwnerPricingFixture.h','src/Test/WorldOwnedStorageTest.cpp','src/World/Streaming/ChunkEmergeCoordinator.cpp','src/World/Streaming/ChunkEmergeCoordinator.h'}
    reconstructed=[]
    for item in prior['refs']:
        p=Path(item['path']);relative=p.relative_to(R).as_posix() if p.is_relative_to(R) else ''
        if relative in changed:
            raw=baseline(relative).encode('utf-8');matches=[x for x in (raw,raw.replace(b'\n',b'\r\n')) if ctx['hashlib'].sha256(x).hexdigest()==item['sha256'] and len(x)==item['bytes']];assert matches
            archive=B/'prior-source'/relative;archive.parent.mkdir(parents=True,exist_ok=True);assert not archive.exists();archive.write_bytes(matches[0]);reconstructed.append(dict(prior_reference=item,archive=ref(archive),commit=contract['baseline_head']))
        else:verify(item)
    for path in changed:ref(R/path)
    for path in ('src/Core/Memory/StlSourceStorage.h','src/Core/Memory/NameStorageSource.h','src/World/Streaming/WorldStreaming.cpp'):ref(R/path)
    assert ': EmergeCoordinator(std::make_unique<UChunkEmergeCoordinator>())' in (R/'src/World/Streaming/WorldStreaming.cpp').read_text(encoding='utf-8')
    negatives=[]
    for name in ('exclude-constructor','missing-bucket','lost-insertion-retry','missing-constructor-cutoff','false-callback-execution'):
        bad=copy.deepcopy(raws['pricing'])
        if name=='exclude-constructor':bad['constructor_storage_included']=False
        elif name=='missing-bucket':bad['samples'][14]['coalescing_requested']-=128
        elif name=='lost-insertion-retry':bad['insertion_refusals'][0]['same_input_retry']=False
        elif name=='missing-constructor-cutoff':bad['constructor_refusals'].pop()
        else:bad['actual_callback_execution']=True
        try:pricing(bad)
        except AssertionError:negatives.append(dict(mutation=name,rejected=True))
        else:raise AssertionError('unrejected C03 control '+name)
    assert ctx['source_snapshot'](R)==reg['source']
    raw=raws['pricing']
    result=dict(status='PASS_M05_C03_FULL_OWNER_PRICE_AND_SHARED_INGRESS_REQUIRES_COMMITTED_ACCEPTANCE',contract=reg['contract'],amendment=ref(D/'S4_02_M05_C03_DEQUE_PROXY_AMENDMENT_2026_12_11.json'),reader=ref(__file__),summary=ref(B/'summary.json'),source_sha256=reg['source']['sha256'],production_ingress_source_bindings=3,actual_mutator_executed=True,actual_callback_execution=False,pricing_samples=18,coordinator_inline_bytes=raw['coordinator_inline_bytes'],coalescing_owner_inline_bytes=raw['owner_inline_bytes'],constructor_requested_bytes=raw['samples'][0]['observed_live'],heap_constructor_requested_bytes=raw['heap_constructor_requested_bytes'],heap_constructor_refusal_positions=raw['heap_constructor_requests'],original_insertion_refusal_positions=15,current_Release_routes=4,canonical_Release_current=True,record_payload_bytes=240,record_node_bytes=304,record_sentinel_bytes=304,fixed_record_source_bytes=344,C02_reused_by_exact_source_projection=True,prior_source_reference_reconstructions=reconstructed,negative_controls=negatives,refs=list(ctx['REFS'].values()),C03_pass_candidate=True,C03_complete=False,M05_complete=False,N14_complete=False,full_S0_S6_complete=False,next_action='C04 actual producer/callback/queue/refusal/consumer ownership;C05 lifecycle9,C06 controls,C07 affected native/Release,C08 aggregate remain mandatory.')
    p=B/'independent-verification.json';assert not p.exists();p.write_text(ctx['json'].dumps(result,indent=2)+'\n',encoding='utf-8');print(result['status'])
if __name__=='__main__':
    try:main()
    except Exception:
        (B/'failed-reader.py').write_bytes(Path(__file__).read_bytes())
        (B/'reader-failure.txt').write_text(traceback.format_exc(),encoding='utf-8')
        raise
